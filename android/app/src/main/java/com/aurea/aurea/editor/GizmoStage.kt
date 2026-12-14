package com.aurea.aurea.editor

import android.graphics.Paint
import android.graphics.Typeface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_ROTATE
import com.aurea.aurea.state.GIZMO_SCALE

/*
 * Desenho do gizmo 3D (1.2.0, pedido do dono: "novo design pra esses negócios
 * do 3D"). Só a aparência: as pontas continuam em GizmoGeometry.tips e o toque
 * em Stage.kt (raio de 24 dp na ponta, 20 dp no quadrado do centro) — nada de
 * interação muda. Cores fixas por eixo como nos editores 3D (X vermelho, Y
 * verde, Z azul), contorno escuro para ler sobre palco claro ou escuro, ponta
 * pela ferramenta (cone = mover, anel = girar, cubo = escala) e a letra do
 * eixo numa plaquinha escura além da ponta. O eixo arrastado acende e os
 * outros esmaecem. Par do iOS: GizmoOverlay em TrackballOverlay.swift.
 */

internal object GizmoInk {
    val X = Color(0xFFFF4D5E)
    val Y = Color(0xFF7BD957)
    val Z = Color(0xFF3D9BFF)
    val Axes = arrayOf(X, Y, Z)
    /** Contorno de tudo (65 %): separa as cores do palco branco e do vídeo. */
    val Halo = Color(0xA60A0E13)
    /** Fundo da plaquinha da letra. */
    val Badge = Color(0xE00A0E13)
    /** Eixo em uso: a cor um terço mais perto do branco (mesmos valores no iOS). */
    val Hot = arrayOf(Color(0xFFFF8893), Color(0xFFA7E58E), Color(0xFF7DBCFF))
}

/** Eixo agarrado agora (−1 = nenhum, 3 = o quadrado do centro na escala). */
internal object GizmoDrag {
    var axis by mutableIntStateOf(-1)
}

/**
 * Dica do leitor de tela da ferramenta [tool] escolhida (o gizmo é desenho, não
 * tem nó próprio): o trackball no Girar, as setas coloridas no Mover/Escala.
 */
@Composable
internal fun gizmoToolHint(store: EditorStore, tool: Int): String? = when {
    store.gizmoTool != tool || store.gizmo == null -> null
    trackballActive(store) -> stringResource(R.string.gizmo_trackball_hint)
    else -> stringResource(R.string.gizmo_axes_hint)
}

private val badgePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
    typeface = Typeface.create(Typeface.DEFAULT, Typeface.BOLD)
    textAlign = Paint.Align.CENTER
}

/** Letra do eixo numa plaquinha escura redonda (lê sobre qualquer fundo). */
internal fun DrawScope.drawAxisBadge(center: Offset, letter: String, color: Color, alpha: Float = 1f) {
    drawCircle(GizmoInk.Badge.copy(alpha = GizmoInk.Badge.alpha * alpha), 8.5.dp.toPx(), center)
    drawCircle(color.copy(alpha = .55f * alpha), 8.5.dp.toPx(), center, style = Stroke(1.dp.toPx()))
    badgePaint.textSize = 11.dp.toPx()
    badgePaint.color = color.copy(alpha = alpha).toArgb()
    val fm = badgePaint.fontMetrics
    drawIntoCanvas { it.nativeCanvas.drawText(letter, center.x, center.y - (fm.ascent + fm.descent) / 2f, badgePaint) }
}

/**
 * Gizmo 3D nas pontas já posicionadas ([t]: origem + X, Y, Z, 8 números em px
 * do palco). [tool]: GIZMO_MOVE/ROTATE/SCALE.
 */
internal fun DrawScope.drawGizmoHandles(t: FloatArray, tool: Int) {
    if (t.size != 8) return
    val o = Offset(t[0], t[1])
    val active = GizmoDrag.axis
    val gap = 7.dp.toPx()
    val haloExtra = 3.dp.toPx()
    // O eixo agarrado por cima dos outros.
    val order = (0..2).sortedBy { if (it == active) 1 else 0 }
    for (k in order) {
        val tip = Offset(t[(k + 1) * 2], t[(k + 1) * 2 + 1])
        val v = tip - o
        val len = v.getDistance()
        if (len < 1f) continue
        val dir = v / len
        val hot = active == k || active == 3
        val dim = active in 0..2 && active != k
        val a = if (dim) .35f else 1f
        val color = (if (hot) GizmoInk.Hot[k] else GizmoInk.Axes[k]).copy(alpha = a)
        val halo = GizmoInk.Halo.copy(alpha = GizmoInk.Halo.alpha * a)
        val w = (if (active == k) 3.5.dp else 2.5.dp).toPx()
        val start = o + dir * gap
        when (tool) {
            GIZMO_SCALE -> {
                val h = (if (active == k || active == 3) 7.5.dp else 6.5.dp).toPx()
                shaft(start, tip - dir * h, color, halo, w, haloExtra)
                cube(tip, h, color, halo)
            }
            GIZMO_ROTATE -> {
                val r = 8.dp.toPx()
                shaft(start, tip - dir * r, color, halo, w, haloExtra)
                drawCircle(halo, r, tip, style = Stroke(w + haloExtra))
                drawCircle(color, r, tip, style = Stroke(w))
            }
            else -> {
                // Cone: base 7 dp antes da ponta, bico 9 dp depois (o centro do toque fica no corpo dele).
                val half = (if (active == k) 7.5.dp else 6.5.dp).toPx()
                val baseC = tip - dir * 7.dp.toPx()
                val apex = tip + dir * 9.dp.toPx()
                val n = Offset(-dir.y, dir.x) * half
                shaft(start, baseC, color, halo, w, haloExtra)
                val cone = Path().apply {
                    moveTo(apex.x, apex.y)
                    lineTo(baseC.x + n.x, baseC.y + n.y)
                    lineTo(baseC.x - n.x, baseC.y - n.y)
                    close()
                }
                drawPath(cone, halo, style = Stroke(haloExtra, join = StrokeJoin.Round))
                drawPath(cone, color)
            }
        }
        drawAxisBadge(tip + dir * 22.dp.toPx(), "XYZ"[k].toString(), color, if (dim) .45f else 1f)
    }
    // Centro: quadrado branco na escala (escala uniforme), ponto branco nas outras.
    if (tool == GIZMO_SCALE) {
        val h = (if (active == 3) 7.5.dp else 6.5.dp).toPx()
        cube(o, h, Color.White, GizmoInk.Halo)
    } else {
        drawCircle(GizmoInk.Halo, 5.5.dp.toPx(), o)
        drawCircle(Color.White, 3.5.dp.toPx(), o)
    }
}

private fun DrawScope.shaft(a: Offset, b: Offset, color: Color, halo: Color, w: Float, haloExtra: Float) {
    if ((b - a).getDistance() < 1f) return
    drawLine(halo, a, b, w + haloExtra, cap = StrokeCap.Round)
    drawLine(color, a, b, w, cap = StrokeCap.Round)
}

private fun DrawScope.cube(c: Offset, h: Float, color: Color, halo: Color) {
    val e = 1.5.dp.toPx()
    drawRoundRect(halo, c - Offset(h + e, h + e), Size(2 * (h + e), 2 * (h + e)), CornerRadius(3.dp.toPx()))
    drawRoundRect(color, c - Offset(h, h), Size(2 * h, 2 * h), CornerRadius(2.dp.toPx()))
}
