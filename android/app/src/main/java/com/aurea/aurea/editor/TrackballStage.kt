package com.aurea.aurea.editor

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.input.pointer.AwaitPointerEventScope
import androidx.compose.ui.input.pointer.PointerEvent
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_ROTATE
import com.aurea.aurea.ui.theme.AureaSkin
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.roundToInt
import kotlin.math.sin

/*
 * Girar do gizmo 3D: três arcos brancos finos no pivô, perpendiculares aos eixos
 * LOCAIS X/Y/Z (só a metade da frente), com um pontinho para pegar e a letra.
 * Por dentro o giro é livre e, em ×1,25 do raio, em volta da vista (o anel de
 * fora só aparece enquanto é usado). Toda a conta (orientação na vista, toque,
 * arrasto e Euler sem salto) é do motor (core/Trackball.hpp); aqui só se desenha
 * e se repassa o dedo. Par do iOS: TrackballOverlay.swift.
 */

/** Raio dos arcos na tela (o giro em volta da vista fica em ×1,25). */
internal val TrackballRadius = 62.dp
private const val ViewRingScale = 1.25f   // trackball::kViewRingScale

/** Parte agarrada agora (−1 = nenhuma), quanto girou (graus) e onde o pontinho estava no arco (radianos). */
internal object TrackballDrag {
    var part by mutableIntStateOf(-1)
    var degrees by mutableFloatStateOf(0f)
    var seat by mutableFloatStateOf(0f)
}

/** Ferramenta Girar numa camada 3D (sem parte de forma 3D escolhida): o trackball substitui as alças. */
internal fun trackballActive(store: EditorStore): Boolean =
    store.gizmoTool == GIZMO_ROTATE && store.gizmoAxes && store.selection.size == 1 &&
        store.shapePartOf(store.primary) < 0

/** Dica de acessibilidade da ferramenta Girar (o trackball não tem nó próprio: é desenho). */
@Composable
internal fun trackballHint(store: EditorStore): String? =
    if (trackballActive(store)) stringResource(R.string.gizmo_trackball_hint) else null

/** Ponto do arco [ring] no ângulo [a] (raio 1, vista: x, y para baixo, z para dentro). [t] é o de queryTrackball. */
private fun ringPoint(t: FloatArray, ring: Int, a: Float, out: FloatArray) {
    val u = 2 + ((ring + 1) % 3) * 3
    val v = 2 + ((ring + 2) % 3) * 3
    val ca = cos(a)
    val sa = sin(a)
    for (i in 0..2) out[i] = ca * t[u + i] + sa * t[v + i]
}

private const val RingSteps = 96

/**
 * Onde fica o pontinho de cada arco: na metade da frente, o ponto mais longe do
 * centro e longe dos outros pontinhos; no empate (arco de frente para a câmera),
 * o lado de cima à direita. Ângulos em radianos.
 */
internal fun trackballSeats(t: FloatArray): FloatArray {
    val seats = FloatArray(3)
    val placed = ArrayList<Offset>(3)
    val p = FloatArray(3)
    for (ring in 0..2) {
        var best = -Float.MAX_VALUE
        var at = Offset(0f, -1f)
        for (i in 0 until RingSteps) {
            val a = (i * 2.0 * Math.PI / RingSteps).toFloat()
            ringPoint(t, ring, a, p)
            if (p[2] > .05f) continue
            val q = Offset(p[0], p[1])
            var score = q.getDistance() + .06f * (q.x - q.y)
            if (p[2] > -.25f) score -= 1f   // de perfil na ponta do arco: só se não houver outro lugar
            if (placed.any { (it - q).getDistance() < .5f }) score -= 100f
            if (score > best) { best = score; at = q; seats[ring] = a }
        }
        placed += at
    }
    return seats
}

/** Desenha os arcos do Girar. Falso = não há (a ferramenta usa o desenho antigo). */
internal fun DrawScope.drawTrackball(store: EditorStore, m: StageMapper): Boolean {
    if (!trackballActive(store)) return false
    val id = store.primary ?: return false
    val t = store.queryTrackball(id) ?: return false
    val c = Offset(m.sx(t[0]), m.sy(t[1]))
    val r = TrackballRadius.toPx()
    val active = TrackballDrag.part
    val tag = if (active >= 0) "${TrackballDrag.degrees.roundToInt()}°" else ""
    val p = FloatArray(3)
    fun at(ring: Int, a: Float): Offset { ringPoint(t, ring, a, p); return Offset(c.x + r * p[0], c.y + r * p[1]) }
    if (active == 3) {
        val rv = r * ViewRingScale
        gizmoPath(Path().apply { addOval(Rect(c, rv)) }, GizmoInk.Line, GizmoInk.Thick)
        gizmoWord(tag, gizmoTagAt(c - Offset(0f, rv)))
    }
    if (active != 3) {
        val seats = trackballSeats(t)
        for (ring in 0..2) {
            val on = active == ring
            if (active in 0..2 && !on) continue   // em uso: só o arco agarrado
            val seat = if (on) TrackballDrag.seat else seats[ring]
            if (on) {
                // O pontinho anda com o objeto; a fatia vai de onde ele saiu até onde está.
                val sweep = Math.toRadians(TrackballDrag.degrees.toDouble()).toFloat().coerceIn(-2f * PI.toFloat(), 2f * PI.toFloat())
                val wedge = Path().apply {
                    moveTo(c.x, c.y)
                    for (i in 0..48) at(ring, seat - sweep * (1f - i / 48f)).let { lineTo(it.x, it.y) }
                    close()
                }
                drawPath(wedge, AureaSkin.brand.copy(alpha = .22f))
            }
            gizmoPath(frontArc(ring, t, ::at), if (on) GizmoInk.Line else GizmoInk.Arc, if (on) GizmoInk.Thick else 1.5.dp)
            val dot = at(ring, seat)
            if (active == 4) continue   // giro livre: só os arcos
            gizmoDot(dot, if (on) 5.dp else 3.8.dp)
            if (on) gizmoWord(tag, gizmoTagAt(dot))
            else {
                val q = dot - c
                val l = q.getDistance()
                val out = if (l > 1f) q / l else Offset(0f, -1f)
                gizmoWord("XYZ"[ring].toString(), dot + out * 14.dp.toPx(), GizmoInk.Letter, 11.dp)
            }
        }
    }
    gizmoCenter(c)
    return true
}

/** A metade da frente do arco num traço só (sem emendas, para a transparência não somar). */
private fun frontArc(ring: Int, t: FloatArray, at: (Int, Float) -> Offset): Path {
    val step = (2.0 * Math.PI / RingSteps).toFloat()
    val p = FloatArray(3)
    fun front(i: Int): Boolean { ringPoint(t, ring, i * step, p); return p[2] <= 0f }
    val path = Path()
    // Começa onde a frente começa; arco todo de frente (plano da tela) fecha a volta.
    val start = (0 until RingSteps).firstOrNull { front(it) && !front((it + RingSteps - 1) % RingSteps) }
    if (start == null && !front(0)) return path
    for (i in 0..RingSteps) {
        val k = (start ?: 0) + i
        if (start != null && !front(k % RingSteps)) break
        val q = at(ring, k * step)
        if (i == 0) path.moveTo(q.x, q.y) else path.lineTo(q.x, q.y)
    }
    return path
}

/**
 * Toque no trackball: arcos primeiro (~14 dp), depois o anel de fora,
 * depois o miolo. A parte tocada vale o gesto inteiro; o motor devolve a
 * Rotação XYZ a cada passo (absoluta desde o toque, sem salto em ±180°) e ela
 * entra pelo caminho do gizmo (chave automática + um passo de desfazer).
 * Falso = o dedo não pegou o trackball (o palco segue com o toque).
 */
internal suspend fun AwaitPointerEventScope.trackballGesture(
    store: EditorStore,
    m: StageMapper,
    down: PointerInputChange,
    slop: Float,
): Boolean {
    if (!trackballActive(store)) return false
    val id = store.primary ?: return false
    if (store.detail?.locked != false) return false
    val t = store.queryTrackball(id) ?: return false
    val cx = m.sx(t[0])
    val cy = m.sy(t[1])
    val r = TrackballRadius.toPx()
    val gx = down.position.x - cx
    val gy = down.position.y - cy
    val part = AureaEngine.trackballHit(t.copyOfRange(2, 11), gx, gy, r, 14.dp.toPx())
    if (part < 0) return false
    down.consume()
    val args = FloatArray(27)
    t.copyInto(args, 0, 11, 20)           // F
    t.copyInto(args, 9, 20, 23)           // Rotação no toque
    t.copyInto(args, 12, 20, 23)          // anterior = início
    args[18] = 1f                         // Q acumulado = identidade
    args[19] = part.toFloat()
    args[20] = gx; args[21] = gy
    args[26] = r
    var prevX = gx
    var prevY = gy
    var began = false
    var moved = false
    var pinch: PointerEvent? = null
    TrackballDrag.degrees = 0f
    TrackballDrag.seat = if (part < 3) trackballSeats(t)[part] else 0f
    TrackballDrag.part = part
    val label = when (part) {
        0, 1, 2 -> "girar no eixo ${"XYZ"[part]}"
        3 -> "girar na vista"
        else -> "girar livre"
    }
    try {
        while (true) {
            val e = awaitPointerEvent()
            if (e.changes.count { it.pressed } > 1) {
                if (store.sceneEditor && SceneWorkspaceHost.pointer == null) pinch = e
                break
            }
            val ch = e.changes.firstOrNull { it.id == down.id } ?: break
            ch.consume()
            if (!ch.pressed) break
            val x = ch.position.x - cx
            val y = ch.position.y - cy
            if (!moved && hypot(x - gx, y - gy) < slop) continue
            moved = true
            if (x == prevX && y == prevY) continue
            args[22] = prevX; args[23] = prevY
            args[24] = x; args[25] = y
            val out = AureaEngine.trackballDrag(args)
            prevX = x; prevY = y
            if (out.size != 7) continue
            if (!began) {
                if (store.playing) store.pause()
                store.beginGesture(label)
                began = true
            }
            out.copyInto(args, 12, 0, 3)      // continuidade: o próximo passo parte daqui
            out.copyInto(args, 15, 3, 7)
            // Quanto girou: o giro acumulado na vista, medido no eixo do arco (ou no que houver, no giro livre).
            TrackballDrag.degrees = trackballDegrees(t, part, out)
            store.gizmoSetComponents(TrackProperty.ROTATION_X, floatArrayOf(out[0], out[1], out[2]))
        }
    } finally {
        if (began) store.endGesture()
        TrackballDrag.part = -1
    }
    pinch?.let { scenePinchGesture(store, m, it) }
    return true
}

/** Graus girados desde o toque ([out]: Euler (3) + quaternion acumulado na vista (x, y, z, w)). */
internal fun trackballDegrees(t: FloatArray, part: Int, out: FloatArray): Float {
    val s = when (part) {
        0, 1, 2 -> out[3] * t[2 + part * 3] + out[4] * t[3 + part * 3] + out[5] * t[4 + part * 3]
        3 -> out[5]
        else -> kotlin.math.sqrt(out[3] * out[3] + out[4] * out[4] + out[5] * out[5])
    }
    val d = Math.toDegrees(2.0 * kotlin.math.atan2(s.toDouble(), out[6].toDouble())).toFloat()
    return if (part == 4 && d > 180f) 360f - d else d
}
