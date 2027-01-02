package com.aurea.aurea.editor

import android.graphics.Paint
import android.graphics.Typeface
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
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
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_SCALE
import com.aurea.aurea.ui.theme.AureaSkin

/*
 * Desenho do gizmo 3D, minimalista (2.0.0, escolhido pelo dono: "tem que ser
 * minimalista igual as coisas agora"). Só a aparência: as pontas continuam em
 * GizmoGeometry.tips e o toque em Stage.kt (raio de 24 dp na ponta, 20 dp no
 * centro). Traço branco fino com sombra suave, sem caixa, sem contorno e sem cor
 * por eixo; a ponta diz a ferramenta (seta aberta = mover, quadradinho = escala)
 * e a letra do eixo fica logo além dela. No arrasto só o eixo em uso aparece,
 * com uma guia comprida e o valor em cima da ponta. O azul do Aurea mora no
 * centro. Par do iOS: GizmoOverlay em TrackballOverlay.swift.
 */

internal object GizmoInk {
    val Line = Color.White
    val Arc = Color(0xD9FFFFFF)
    val Letter = Color(0xBFFFFFFF)
    val Guide = Color(0x59FFFFFF)
    /** Traço parado e em uso. */
    val Thin = 1.6.dp
    val Thick = 2.2.dp
}

/** Eixo agarrado agora (−1 = nenhum, 3 = o centro na escala) e o valor mostrado na ponta dele. */
internal object GizmoDrag {
    var axis by mutableIntStateOf(-1)
    var value by mutableStateOf("")
}

/**
 * Dica do leitor de tela da ferramenta [tool] escolhida (o gizmo é desenho, não
 * tem nó próprio): os arcos no Girar, as setas no Mover/Escala.
 */
@Composable
internal fun gizmoToolHint(store: EditorStore, tool: Int): String? = when {
    store.gizmoTool != tool || store.gizmo == null -> null
    trackballActive(store) -> stringResource(R.string.gizmo_trackball_hint)
    else -> stringResource(R.string.gizmo_axes_hint)
}

private val wordPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
    typeface = Typeface.create(Typeface.DEFAULT, Typeface.BOLD)
    textAlign = Paint.Align.CENTER
    strokeJoin = Paint.Join.ROUND
}

/** Texto solto do gizmo (letra do eixo ou valor), com a mesma sombra suave dos traços. */
internal fun DrawScope.gizmoWord(text: String, center: Offset, color: Color = GizmoInk.Line, size: Dp = 13.dp) {
    if (text.isEmpty()) return
    wordPaint.textSize = size.toPx()
    val fm = wordPaint.fontMetrics
    val y = center.y - (fm.ascent + fm.descent) / 2f
    drawIntoCanvas {
        wordPaint.style = Paint.Style.STROKE
        for ((w, a) in SoftLayers) {
            wordPaint.strokeWidth = w.dp.toPx() * .7f
            wordPaint.color = Color.Black.copy(alpha = a).toArgb()
            it.nativeCanvas.drawText(text, center.x, y, wordPaint)
        }
        wordPaint.style = Paint.Style.FILL
        wordPaint.color = color.toArgb()
        it.nativeCanvas.drawText(text, center.x, y, wordPaint)
    }
}

/** Sombra suave em três véus (quanto passa do traço, opacidade): lê sobre vídeo claro sem virar contorno. */
private val SoftLayers = arrayOf(6f to .07f, 3.5f to .11f, 1.6f to .16f)

internal fun DrawScope.gizmoLine(a: Offset, b: Offset, color: Color, w: Dp) {
    if ((b - a).getDistance() < 1f) return
    for ((e, k) in SoftLayers) drawLine(Color.Black.copy(alpha = k * color.alpha), a, b, (w + e.dp).toPx(), cap = StrokeCap.Round)
    drawLine(color, a, b, w.toPx(), cap = StrokeCap.Round)
}

internal fun DrawScope.gizmoPath(path: Path, color: Color, w: Dp) {
    for ((e, k) in SoftLayers) drawPath(path, Color.Black.copy(alpha = k * color.alpha), style = Stroke((w + e.dp).toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
    drawPath(path, color, style = Stroke(w.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round))
}

internal fun DrawScope.gizmoDot(c: Offset, r: Dp, color: Color = GizmoInk.Line) {
    for ((e, k) in SoftLayers) drawCircle(Color.Black.copy(alpha = k), (r + (e / 2f).dp).toPx(), c)
    drawCircle(color, r.toPx(), c)
}

/** O centro: o ponto azul do Aurea dentro do branco. */
internal fun DrawScope.gizmoCenter(c: Offset, grabbed: Boolean = false) {
    gizmoDot(c, if (grabbed) 6.dp else 4.6.dp)
    drawCircle(AureaSkin.brand, (if (grabbed) 4.4.dp else 3.2.dp).toPx(), c)
}

/**
 * Gizmo 3D nas pontas já posicionadas ([t]: origem + X, Y, Z, 8 números em px
 * do palco). [tool]: GIZMO_MOVE/ROTATE/SCALE.
 */
internal fun DrawScope.drawGizmoHandles(t: FloatArray, tool: Int) {
    if (t.size != 8) return
    val o = Offset(t[0], t[1])
    val active = GizmoDrag.axis
    for (k in 2 downTo 0) {
        val on = active == k
        if (active in 0..2 && !on) continue   // em uso: só o eixo agarrado
        val tip = Offset(t[(k + 1) * 2], t[(k + 1) * 2 + 1])
        val v = tip - o
        val len = v.getDistance()
        if (len < 1f) continue
        val dir = v / len
        val n = Offset(-dir.y, dir.x)
        val w = if (on) GizmoInk.Thick else GizmoInk.Thin
        if (on) {
            val reach = dir * 420.dp.toPx()
            drawLine(GizmoInk.Guide, o - reach, o + reach, 1.dp.toPx())
        }
        gizmoLine(o + dir * 9.dp.toPx(), tip, GizmoInk.Line, w)
        if (tool == GIZMO_SCALE) gizmoSquare(tip, if (on) 5.dp else 3.8.dp)
        else {
            val back = tip - dir * 8.dp.toPx()
            val side = n * 6.dp.toPx()
            gizmoPath(Path().apply { moveTo((back + side).x, (back + side).y); lineTo(tip.x, tip.y); lineTo((back - side).x, (back - side).y) }, GizmoInk.Line, w)
        }
        if (on) gizmoWord(GizmoDrag.value, gizmoTagAt(tip))
        else gizmoWord("XYZ"[k].toString(), tip + dir * 15.dp.toPx(), GizmoInk.Letter, 11.dp)
    }
    gizmoCenter(o, grabbed = active == 3)
    if (active == 3) gizmoWord(GizmoDrag.value, gizmoTagAt(o))
}

/** O valor fica 24 dp acima da ponta; perto do alto do palco, embaixo dela. */
internal fun DrawScope.gizmoTagAt(tip: Offset): Offset {
    val gap = 24.dp.toPx()
    val edge = 28.dp.toPx().coerceAtMost(size.width / 2f)
    return Offset(tip.x.coerceIn(edge, size.width - edge), if (tip.y - gap < 10.dp.toPx()) tip.y + gap else tip.y - gap)
}

private fun DrawScope.gizmoSquare(c: Offset, h: Dp) {
    for ((e, k) in SoftLayers) {
        val r = (h + (e / 2f).dp).toPx()
        drawRoundRect(Color.Black.copy(alpha = k), c - Offset(r, r), Size(2 * r, 2 * r), CornerRadius((1.6f + e / 2f).dp.toPx()))
    }
    val r = h.toPx()
    drawRoundRect(GizmoInk.Line, c - Offset(r, r), Size(2 * r, 2 * r), CornerRadius(1.6.dp.toPx()))
}
