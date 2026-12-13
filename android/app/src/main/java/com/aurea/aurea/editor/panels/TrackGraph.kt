package com.aurea.aurea.editor.panels

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.ceil
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.abs

/**
 * O gráfico de valor/velocidade da trilha escolhida e das IRMÃS dela (X/Y/Z,
 * componentes do mesmo parâmetro), desenhado com a mesma conta do motor
 * ([graphCurve]): nos frames inteiros o traço passa pelo valor renderizado.
 * Arrastar valor escreve a trilha original; a velocidade é a derivada da
 * curva, em unidades/s, e as alças encostam nela.
 */
@Composable
internal fun TrackGraph(store: EditorStore, layer: Long, track: List<KeyframeRow>, speed: Boolean) {
    val first = track.firstOrNull() ?: return
    val fps = store.project.fps.coerceAtLeast(1f)
    val revision = store.curveRevision
    val layerKeys = store.keysForLayer(layer).orEmpty()
    // O grupo inteiro aparece; a trilha escolhida vai por último (por cima) e é a editável.
    val group = remember(layerKeys, track) { graphGroup(layerKeys, track).sortedBy { if (it[0].sameTrack(first)) 1 else 0 } }
    // Velocidade da POSIÇÃO com dois ou mais eixos marcados nos mesmos
    // instantes: a curva ativa é a velocidade espacial (o módulo, como no AE)
    // e as alças mexem na curva comum dos eixos.
    val spatialAxes = remember(group, speed) {
        if (!speed || first.property !in 0..2) emptyList()
        else group.filter { !it[0].sameTrack(first) && it[0].property in 0..2 && it[0].effectIndex == first.effectIndex }
            .filter { axis -> track.all { k -> axis.any { it.time == k.time } } }
    }
    val spatial = spatialAxes.isNotEmpty()
    val handles = remember(layer, track, revision, speed, fps, spatialAxes) {
        when {
            !speed -> emptyList()
            spatial -> spatialSpeedHandles(store, layer, track, spatialAxes, fps)
            else -> speedHandles(store, layer, track, fps)
        }
    }
    val currentHandles by rememberUpdatedState(handles)
    val curves = remember(group, revision) { group.map { t -> curveKeys(t) { easeOf(store, layer, it) } } }
    val currentGroup by rememberUpdatedState(group)
    // Bugs 0.3.4 (bug 10): a identidade do GRUPO sem a ordem (a trilha escolhida vai
    // por último em `group`). Trocar a trilha editável dentro do grupo (tocar num
    // ponto do X com o Y escolhido) não reinicia o gesto, a janela nem a seleção:
    // o dedo segue arrastando o ponto tocado.
    val groupKey = remember(group) { group.map { "${it[0].property}:${it[0].effectIndex}:${it[0].paramIndex}" }.sorted().joinToString() }
    val currentFirst by rememberUpdatedState(first)
    val fullFrom = group.minOf { it.first().time }
    val fullTo = max(fullFrom + 1, group.maxOf { it.last().time })
    fun fit(): GraphViewport {
        val values = ArrayList<Float>()
        curves.forEach { keys -> graphCurve(keys, fullFrom.toDouble(), fullTo.toDouble(), 2.0, speed, fps).forEach { values += it.value } }
        if (spatial) spatialSpeedCurve(curves, fullFrom.toDouble(), fullTo.toDouble(), 2.0, fps).forEach { values += it.value }
        if (speed) { handles.forEach { values += it.velocity }; values += 0f } else group.forEach { t -> t.forEach { values += it.value } }
        val low = values.minOrNull() ?: 0f
        val high = values.maxOrNull() ?: 1f
        // Margem relativa à faixa: o piso fixo de 0,1 achatava propriedades de
        // faixa pequena (0..0,05) numa linha no meio do gráfico.
        val span = high - low
        val margin = if (span > 1e-6f) span * 0.12f else max(abs(high) * 0.1f, 0.05f)
        val timeMargin = max(1f, (fullTo.toLong() - fullFrom).toFloat() * 0.06f)
        return GraphViewport(fullFrom - timeMargin, fullTo + timeMargin, low - margin, high + margin)
    }
    var view by remember(layer, groupKey, speed) { mutableStateOf(fit()) }
    val from = floor(view.from).toInt()
    val to = max(from + 1, ceil(view.to).toInt())
    var widthPx by remember { mutableIntStateOf(0) }
    val samples = remember(curves, view, widthPx, speed, fps, spatial) {
        val perFrame = if (widthPx > 0) widthPx / view.duration.toDouble() / 2.0 else 1.0
        val perAxis = curves.map { graphCurve(it, view.from.toDouble(), view.to.toDouble(), perFrame, speed, fps) }
        // Espacial: os eixos ficam apagados embaixo e o módulo é a curva ativa (a última).
        if (spatial) perAxis + listOf(spatialSpeedCurve(curves, view.from.toDouble(), view.to.toDouble(), perFrame, fps)) else perAxis
    }
    // O cabeçote saiu da janela (scrub, play, outro trecho): a janela vai atrás dele.
    // Nunca no meio de um arrasto (como no iOS): a janela pulando movia na tela
    // TODAS as outras bolinhas enquanto o dedo levava uma.
    var dragging by remember { mutableStateOf(false) }
    LaunchedEffect(layer, groupKey) {
        snapshotFlow { store.detail?.localPlayhead }.collect { frame ->
            if (!dragging && frame != null && (frame < view.from || frame > view.to)) {
                val half = view.duration / 2f
                view = view.copy(from = frame - half, to = frame + half)
            }
        }
    }
    val currentTrack by rememberUpdatedState(track)
    var multi by remember(layer, groupKey) { mutableStateOf(false) }
    var picked by remember(layer, groupKey) { mutableStateOf(emptySet<Int>()) }
    LaunchedEffect(track) { picked = picked.intersect(track.map { it.time }.toSet()) }
    val selected = store.selectedKeyframe?.second?.time
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            if (!speed) TextButton(onClick = { multi = !multi; if (!multi) picked = emptySet() }, modifier = Modifier.testTag("curve.multi")) {
                Text(if (multi) stringResource(R.string.i18n_done_n, picked.size) else stringResource(R.string.panel_selecionar), fontSize = 11.sp)
            }
            Text(if (speed) "${"%.3g".format(view.high)} /s" else "%.3g".format(view.high), fontSize = 10.sp, color = AureaColors.Muted, modifier = Modifier.weight(1f))
            Text("−", Modifier.size(48.dp).tocavel { view = view.transform(1 / 1.5f, 0f, 0f) }.wrapContentSize(), color = Color.White)
            Text("+", Modifier.size(48.dp).tocavel { view = view.transform(1.5f, 0f, 0f) }.wrapContentSize(), color = Color.White)
            Text(stringResource(R.string.panel_ajustar), Modifier.heightIn(min = 48.dp).tocavel { view = fit() }.wrapContentHeight().padding(horizontal = 12.dp), fontSize = 11.sp, color = AureaColors.Accent)
        }
        if (multi && !speed) Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.SpaceEvenly) {
            TextButton(onClick = { picked = track.map { it.time }.toSet() }) { Text(stringResource(R.string.common_all), fontSize = 11.sp) }
            TextButton(onClick = { store.copySelectedKeys(layer, track.filter { it.time in picked }) }, enabled = picked.isNotEmpty()) { Text(stringResource(R.string.common_copy), fontSize = 11.sp) }
            TextButton(onClick = {
                val row = store.editingLayers.firstOrNull { it.id == layer }
                val target = track.maxOf { it.time }.toLong() + 1 + (row?.startFrame ?: 0) - (row?.offsetFrames ?: 0)
                if (target in Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong() && store.copySelectedKeys(layer, track.filter { it.time in picked })) {
                    store.pasteSelectedKeysAt(layer, target.toInt())
                }
            }, enabled = picked.isNotEmpty()) { Text(stringResource(R.string.common_duplicate), fontSize = 11.sp) }
            TextButton(onClick = { store.pasteKeyframes(listOf(layer)) }) { Text(stringResource(R.string.common_paste), fontSize = 11.sp) }
            TextButton(onClick = { if (store.editSelectedKeys(layer, track.filter { it.time in picked }, 0, true)) picked = emptySet() }, enabled = picked.isNotEmpty()) { Text(stringResource(R.string.common_delete), fontSize = 11.sp) }
        }
        Canvas(Modifier.weight(1f).fillMaxWidth().clipToBounds().onSizeChanged { widthPx = it.width }.testTag("curve.trackGraph").pointerInput(layer, groupKey, speed) {
            awaitEachGesture {
                val down = awaitFirstDown()
                down.consume()
                if (size.width <= 0 || size.height <= 0) return@awaitEachGesture
                val initial = view
                fun point(key: KeyframeRow) = Offset((key.time - initial.from) / initial.duration * size.width,
                    size.height - (key.value - initial.low) / initial.range * size.height)
                val radius = 28.dp.toPx() // 56 dp de alvo: o dedo acerta a marca sem mirar
                fun handlePoint(h: SpeedHandle) = Offset((h.frame - initial.from) / initial.duration * size.width,
                    size.height - (h.velocity - initial.low) / initial.range * size.height)
                var handle = currentHandles.minByOrNull { (handlePoint(it) - down.position).getDistanceSquared() }
                    ?.takeIf { (handlePoint(it) - down.position).getDistanceSquared() <= radius * radius }
                var key = if (speed) null else currentTrack.minByOrNull { (point(it) - down.position).getDistanceSquared() }
                    ?.takeIf { (point(it) - down.position).getDistanceSquared() <= radius * radius }
                if (key != null) store.selectKeyframe(layer, key)
                // Losango de uma trilha IRMÃ: tocar troca a trilha editável. Bug 10
                // (0.3.4): e o mesmo dedo já arrasta o ponto tocado (antes era preciso
                // soltar e tocar de novo). Na seleção múltipla, só troca (como antes).
                if (key == null && handle == null && !speed) {
                    val editable = currentFirst
                    val sibling = currentGroup.flatten().filter { !it.sameTrack(editable) }
                        .minByOrNull { (point(it) - down.position).getDistanceSquared() }
                        ?.takeIf { (point(it) - down.position).getDistanceSquared() <= radius * radius }
                    if (sibling != null) {
                        store.selectKeyframe(layer, sibling)
                        if (multi) {
                            do { val e = awaitPointerEvent(); e.changes.forEach { it.consume() } } while (e.changes.any { it.pressed })
                            return@awaitEachGesture
                        }
                        key = sibling
                    }
                }
                val originalGroup = key?.let { store.graphKeyGroup(layer, it) }.orEmpty()
                var currentTime = key?.time ?: 0
                val groupTrack = store.keysForLayer(layer).orEmpty().filter { candidate -> originalGroup.any {
                    it.property == candidate.property && it.effectIndex == candidate.effectIndex && it.paramIndex == candidate.paramIndex
                } }
                val previous = key?.let { k -> groupTrack.filter { it.time < k.time }.maxOfOrNull { it.time } }
                val next = key?.let { k -> groupTrack.filter { it.time > k.time }.minOfOrNull { it.time } }
                // 1.2.0 (F10): os valores vizinhos (ímã do valor ao arrastar).
                val neighborValues = key?.let { k ->
                    groupTrack.filter { it.property == k.property && it.time != k.time && (it.time == previous || it.time == next) }.map { it.value }
                }.orEmpty()
                var began = false
                val initialPicked = picked
                val groupKeys = if (multi && key != null) currentTrack.filter { it.time in (if (key.time in picked) picked else setOf(key.time)) } else emptyList()
                var groupDelta = 0
                dragging = key != null || handle != null
                try {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) {
                            if (multi && !began && key != null) picked = if (key.time in initialPicked) initialPicked - key.time else initialPicked + key.time
                            break
                        }
                        if (event.changes.count { it.pressed } > 1 && (key != null || handle != null)) {
                            if (began) { store.endGesture(); began = false }
                            key = null
                            handle = null
                        }
                        val activeKey = key
                        val activeHandle = handle
                        if (activeHandle != null) {
                            val delta = change.position - down.position
                            if (!began && delta.getDistance() < 4.dp.toPx()) continue
                            if (!began) { store.beginGesture("editar velocidade do intervalo"); began = true }
                            val h = activeHandle.changed(activeHandle.frame + delta.x / size.width * initial.duration,
                                activeHandle.velocity - delta.y / size.height * initial.range)
                            // A curva é da PROPRIEDADE, como no painel de curva: os
                            // eixos irmãos levam a mesma (antes, só na camada 3D — na
                            // 2D o X e o Y ficavam com tempos diferentes).
                            if (h != null) store.setKeyframeEasing(layer, activeHandle.key, Interp.BEZIER, h[0], h[1], h[2], h[3], power = activeHandle.power, linkAxes = true)
                        } else if (activeKey != null) {
                            val dy = change.position.y - down.position.y
                            val dx = change.position.x - down.position.x
                            if (!began && kotlin.math.hypot(dx, dy) < 4.dp.toPx()) continue
                            if (!began) { store.beginGesture("editar keyframe no gráfico"); began = true }
                            if (multi && groupKeys.isNotEmpty()) {
                                // Arredonda como o iOS (truncar pedia um frame inteiro antes do 1º passo).
                                val delta = (dx / size.width * initial.duration).let { if (it.isFinite()) kotlin.math.round(it).coerceIn(-1e9f, 1e9f).toInt() else groupDelta }
                                val step = delta.toLong() - groupDelta
                                if (step in Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong() && step != 0L && store.editSelectedKeys(layer, groupKeys.map { it.copy(time = it.time + groupDelta) }, step.toInt())) {
                                    groupDelta = delta
                                    picked = groupKeys.map { it.time + delta }.toSet()
                                }
                                change.consume()
                                continue
                            }
                            val target = graphDragFrame(activeKey.time, dx / size.width * initial.duration, previous, next)
                            val raw = activeKey.value - dy / size.height * initial.range
                            // 1.2.0 (F10): ímã no valor dos vizinhos e nas marcas redondas (6 dp).
                            val value = snapGraphValue(raw, neighborValues, graphGridStep(initial.range), 6.dp.toPx() / size.height * initial.range)
                            currentTime = store.editGraphKeyframe(layer, activeKey.copy(time = currentTime), target, value, originalGroup)
                        } else {
                            val pan = event.calculatePan()
                            val zoom = event.calculateZoom()
                            val center = event.calculateCentroid()
                            if (center.x.isFinite() && center.y.isFinite()) {
                                view = view.transform(zoom, pan.x / size.width, pan.y / size.height,
                                    (center.x / size.width).coerceIn(0f, 1f), (1f - center.y / size.height).coerceIn(0f, 1f))
                            }
                        }
                        event.changes.forEach { it.consume() }
                    }
                } finally { dragging = false; if (began) store.endGesture() }
            }
        }) {
            fun point(frame: Float, value: Float) = Offset((frame - view.from) / view.duration * size.width,
                size.height - (value - view.low) / view.range * size.height)
            for (i in 1..3) {
                drawLine(Color.White.copy(alpha = 0.1f), Offset(size.width * i / 4, 0f), Offset(size.width * i / 4, size.height))
                drawLine(Color.White.copy(alpha = 0.1f), Offset(0f, size.height * i / 4), Offset(size.width, size.height * i / 4))
            }
            val zero = point(view.from, 0f).y
            if (zero in 0f..size.height) drawLine(Color.White.copy(alpha = 0.3f), Offset(0f, zero), Offset(size.width, zero))
            samples.forEachIndexed { index, curve ->
                val active = index == samples.lastIndex
                val path = Path()
                curve.forEachIndexed { i, sample ->
                    val p = point(sample.frame, sample.value)
                    if (i == 0) path.moveTo(p.x, p.y) else path.lineTo(p.x, p.y)
                }
                val color = if (active) AureaColors.Accent else axisColor(group[index][0]).copy(alpha = .55f)
                drawPath(path, color, style = Stroke((if (active) 2f else 1.5f).dp.toPx()))
                if (!active && !speed) group[index].forEach { key ->
                    drawCircle(color, 4.dp.toPx(), point(key.time.toFloat(), key.value))
                }
            }
            handles.forEach { h ->
                val p = point(h.frame, h.velocity)
                drawLine(AureaColors.Muted, point((if(h.incoming) h.end.time else h.key.time).toFloat(), h.velocity), p)
                drawCircle(AureaColors.Accent, 9.dp.toPx(), p, style = Stroke(2.5.dp.toPx()))
            }
            if (!speed) track.forEach { key ->
                drawCircle(if ((multi && key.time in picked) || (!multi && key.time == selected)) Color.White else AureaColors.Accent, 8.dp.toPx(), point(key.time.toFloat(), key.value))
            }
            store.detail?.localPlayhead?.let { frame ->
                val x = point(frame.toFloat(), 0f).x
                if (x in 0f..size.width) drawLine(AureaColors.Danger, Offset(x, 0f), Offset(x, size.height), 1.dp.toPx())
            }
        }
        Row(Modifier.fillMaxWidth()) {
            Text("${"%.3g".format(view.low)}${if (speed) " /s" else ""}", fontSize = 10.sp, color = AureaColors.Muted, modifier = Modifier.weight(1f))
            Text("${from}–${to} f", fontSize = 10.sp, color = AureaColors.Muted)
        }
    }
}

/** Cor do eixo de uma trilha irmã (X vermelho, Y verde, Z azul; o resto neutro). */
private fun axisColor(key: KeyframeRow): Color = when {
    key.property >= com.aurea.aurea.engine.TrackProperty.EFFECT_PARAM -> when (key.paramIndex % 4) {
        0 -> Color(0xFFFF6B6B); 1 -> Color(0xFF6BD67A); 2 -> Color(0xFF5B9BFF); else -> AureaColors.Muted
    }
    key.property in 0..11 -> when (key.property % 3) { 0 -> Color(0xFFFF6B6B); 1 -> Color(0xFF6BD67A); else -> Color(0xFF5B9BFF) }
    else -> AureaColors.Muted
}
