package com.aurea.aurea.ui.theme

// GERADO por tools/icons/build_bold_icons.py. Não edite à mão: mude o script e rode de novo.

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.unit.Dp

/**
 * UI v2: ícones encorpados (traço grosso, cantos redondos e meio-tom) da barra de
 * reprodução e do painel da camada. Mesma geometria do `AureaBoldIcons.swift`.
 */
enum class BoldGlyph { Undo, Redo, Previous, Next, Play, Pause, Bookmark, BookmarkFill, Copy, Sidebar, Close, Speed, Speaker, SpeakerMute, TrimStart, Split, TrimEnd, MoveStart, ExtendStart, MoveEnd, ExtendEnd, ColorFill, BorderShadow, BlendOpacity, Mask, MoveTransform, MotionSculpt, EditText, EditPoints, EditDrawing, EditShape, Group, Camera, Light, Particles, Material, Presets, Effects, CutTransition, Ungroup }

@Composable
fun BoldIcon(glyph: BoldGlyph, size: Dp, tint: Color, modifier: Modifier = Modifier) {
    val parts = BoldIconData.parts(glyph)
    Canvas(modifier.size(size)) {
        val k = this.size.minDimension / 24f
        scale(k, k, pivot = Offset.Zero) {
            for (p in parts) when (p.style) {
                BoldIconData.LINE -> drawPath(p.path, tint, style = BoldIconData.Line)
                BoldIconData.DASH -> drawPath(p.path, tint, style = BoldIconData.Dash)
                BoldIconData.SOLID -> { drawPath(p.path, tint); drawPath(p.path, tint, style = BoldIconData.Soft) }
                BoldIconData.DOT -> drawPath(p.path, tint, style = BoldIconData.Dot)
                else -> drawPath(p.path, tint.copy(alpha = tint.alpha * BoldIconData.TONE_ALPHA))
            }
        }
    }
}

internal class BoldPart(val style: Int, val path: Path)

internal object BoldIconData {
    const val LINE = 0
    const val DASH = 1
    const val SOLID = 2
    const val DOT = 4
    const val TONE_ALPHA = 0.34f
    val Line = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round)
    val Dash = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round, pathEffect = PathEffect.dashPathEffect(floatArrayOf(2.3f, 2.5f)))
    val Soft = Stroke(1.2f, join = StrokeJoin.Round)
    val Dot = Stroke(2.2f, cap = StrokeCap.Round, join = StrokeJoin.Round, pathEffect = PathEffect.dashPathEffect(floatArrayOf(0.01f, 3.5f)))

    private val cache = HashMap<BoldGlyph, List<BoldPart>>()

    fun parts(g: BoldGlyph): List<BoldPart> = cache.getOrPut(g) {
        raw(g).map { (style, ops) -> BoldPart(style, decode(ops)) }
    }

    /** 0 = M x y · 1 = L x y · 2 = C x1 y1 x2 y2 x y · 3 = Z */
    private fun decode(o: FloatArray): Path = Path().apply {
        var i = 0
        while (i < o.size) {
            when (o[i].toInt()) {
                0 -> { moveTo(o[i + 1], o[i + 2]); i += 3 }
                1 -> { lineTo(o[i + 1], o[i + 2]); i += 3 }
                2 -> { cubicTo(o[i + 1], o[i + 2], o[i + 3], o[i + 4], o[i + 5], o[i + 6]); i += 7 }
                else -> { close(); i += 1 }
            }
        }
    }

    private fun raw(g: BoldGlyph): List<Pair<Int, FloatArray>> = when (g) {
        BoldGlyph.Undo -> listOf(
            0 to floatArrayOf(0f, 8.6f, 3.4f, 1f, 4f, 8f, 1f, 8.6f, 12.6f),
            0 to floatArrayOf(0f, 4.6f, 8f, 1f, 14f, 8f, 2f, 17.3f, 8f, 20f, 10.7f, 20f, 14f, 2f, 20f, 17.3f, 17.3f, 20f, 14f, 20f, 1f, 9.5f, 20f),
        )
        BoldGlyph.Redo -> listOf(
            0 to floatArrayOf(0f, 15.4f, 3.4f, 1f, 20f, 8f, 1f, 15.4f, 12.6f),
            0 to floatArrayOf(0f, 19.4f, 8f, 1f, 10f, 8f, 2f, 6.7f, 8f, 4f, 10.7f, 4f, 14f, 2f, 4f, 17.3f, 6.7f, 20f, 10f, 20f, 1f, 14.5f, 20f),
        )
        BoldGlyph.Previous -> listOf(
            2 to floatArrayOf(0f, 5.2f, 4.6f, 1f, 5.6f, 4.6f, 2f, 6.373f, 4.6f, 7f, 5.227f, 7f, 6f, 1f, 7f, 18f, 2f, 7f, 18.773f, 6.373f, 19.4f, 5.6f, 19.4f, 1f, 5.2f, 19.4f, 2f, 4.427f, 19.4f, 3.8f, 18.773f, 3.8f, 18f, 1f, 3.8f, 6f, 2f, 3.8f, 5.227f, 4.427f, 4.6f, 5.2f, 4.6f, 3f),
            2 to floatArrayOf(0f, 19.6f, 5.4f, 1f, 9.6f, 12f, 1f, 19.6f, 18.6f, 3f),
        )
        BoldGlyph.Next -> listOf(
            2 to floatArrayOf(0f, 18.8f, 4.6f, 1f, 18.4f, 4.6f, 2f, 17.627f, 4.6f, 17f, 5.227f, 17f, 6f, 1f, 17f, 18f, 2f, 17f, 18.773f, 17.627f, 19.4f, 18.4f, 19.4f, 1f, 18.8f, 19.4f, 2f, 19.573f, 19.4f, 20.2f, 18.773f, 20.2f, 18f, 1f, 20.2f, 6f, 2f, 20.2f, 5.227f, 19.573f, 4.6f, 18.8f, 4.6f, 3f),
            2 to floatArrayOf(0f, 4.4f, 5.4f, 1f, 14.4f, 12f, 1f, 4.4f, 18.6f, 3f),
        )
        BoldGlyph.Play -> listOf(
            2 to floatArrayOf(0f, 7.2f, 4.8f, 1f, 19.6f, 12f, 1f, 7.2f, 19.2f, 3f),
        )
        BoldGlyph.Pause -> listOf(
            2 to floatArrayOf(0f, 7.5f, 4.6f, 1f, 8.5f, 4.6f, 2f, 9.439f, 4.6f, 10.2f, 5.361f, 10.2f, 6.3f, 1f, 10.2f, 17.7f, 2f, 10.2f, 18.639f, 9.439f, 19.4f, 8.5f, 19.4f, 1f, 7.5f, 19.4f, 2f, 6.561f, 19.4f, 5.8f, 18.639f, 5.8f, 17.7f, 1f, 5.8f, 6.3f, 2f, 5.8f, 5.361f, 6.561f, 4.6f, 7.5f, 4.6f, 3f),
            2 to floatArrayOf(0f, 15.5f, 4.6f, 1f, 16.5f, 4.6f, 2f, 17.439f, 4.6f, 18.2f, 5.361f, 18.2f, 6.3f, 1f, 18.2f, 17.7f, 2f, 18.2f, 18.639f, 17.439f, 19.4f, 16.5f, 19.4f, 1f, 15.5f, 19.4f, 2f, 14.561f, 19.4f, 13.8f, 18.639f, 13.8f, 17.7f, 1f, 13.8f, 6.3f, 2f, 13.8f, 5.361f, 14.561f, 4.6f, 15.5f, 4.6f, 3f),
        )
        BoldGlyph.Bookmark -> listOf(
            3 to floatArrayOf(0f, 6f, 5.6f, 2f, 6f, 4.4f, 6.9f, 3.5f, 8.1f, 3.5f, 1f, 15.9f, 3.5f, 2f, 17.1f, 3.5f, 18f, 4.4f, 18f, 5.6f, 1f, 18f, 20.4f, 1f, 12f, 16.2f, 1f, 6f, 20.4f, 3f),
            0 to floatArrayOf(0f, 6f, 5.6f, 2f, 6f, 4.4f, 6.9f, 3.5f, 8.1f, 3.5f, 1f, 15.9f, 3.5f, 2f, 17.1f, 3.5f, 18f, 4.4f, 18f, 5.6f, 1f, 18f, 20.4f, 1f, 12f, 16.2f, 1f, 6f, 20.4f, 3f),
        )
        BoldGlyph.BookmarkFill -> listOf(
            2 to floatArrayOf(0f, 6f, 5.6f, 2f, 6f, 4.4f, 6.9f, 3.5f, 8.1f, 3.5f, 1f, 15.9f, 3.5f, 2f, 17.1f, 3.5f, 18f, 4.4f, 18f, 5.6f, 1f, 18f, 20.4f, 1f, 12f, 16.2f, 1f, 6f, 20.4f, 3f),
        )
        BoldGlyph.Copy -> listOf(
            0 to floatArrayOf(0f, 3.6f, 13.4f, 1f, 3.6f, 6.2f, 2f, 3.6f, 4.76f, 4.76f, 3.6f, 6.2f, 3.6f, 1f, 13.4f, 3.6f),
            3 to floatArrayOf(0f, 11.2f, 8.6f, 1f, 18f, 8.6f, 2f, 19.436f, 8.6f, 20.6f, 9.764f, 20.6f, 11.2f, 1f, 20.6f, 18f, 2f, 20.6f, 19.436f, 19.436f, 20.6f, 18f, 20.6f, 1f, 11.2f, 20.6f, 2f, 9.764f, 20.6f, 8.6f, 19.436f, 8.6f, 18f, 1f, 8.6f, 11.2f, 2f, 8.6f, 9.764f, 9.764f, 8.6f, 11.2f, 8.6f, 3f),
            0 to floatArrayOf(0f, 11.2f, 8.6f, 1f, 18f, 8.6f, 2f, 19.436f, 8.6f, 20.6f, 9.764f, 20.6f, 11.2f, 1f, 20.6f, 18f, 2f, 20.6f, 19.436f, 19.436f, 20.6f, 18f, 20.6f, 1f, 11.2f, 20.6f, 2f, 9.764f, 20.6f, 8.6f, 19.436f, 8.6f, 18f, 1f, 8.6f, 11.2f, 2f, 8.6f, 9.764f, 9.764f, 8.6f, 11.2f, 8.6f, 3f),
        )
        BoldGlyph.Sidebar -> listOf(
            3 to floatArrayOf(0f, 9.6f, 4.5f, 1f, 6f, 4.5f, 2f, 4.34f, 4.5f, 3f, 5.84f, 3f, 7.5f, 1f, 3f, 16.5f, 2f, 3f, 18.16f, 4.34f, 19.5f, 6f, 19.5f, 1f, 9.6f, 19.5f, 3f),
            0 to floatArrayOf(0f, 6f, 4.5f, 1f, 18f, 4.5f, 2f, 19.657f, 4.5f, 21f, 5.843f, 21f, 7.5f, 1f, 21f, 16.5f, 2f, 21f, 18.157f, 19.657f, 19.5f, 18f, 19.5f, 1f, 6f, 19.5f, 2f, 4.343f, 19.5f, 3f, 18.157f, 3f, 16.5f, 1f, 3f, 7.5f, 2f, 3f, 5.843f, 4.343f, 4.5f, 6f, 4.5f, 3f),
            0 to floatArrayOf(0f, 9.6f, 4.5f, 1f, 9.6f, 19.5f),
        )
        BoldGlyph.Close -> listOf(
            0 to floatArrayOf(0f, 6.2f, 6.2f, 1f, 17.8f, 17.8f),
            0 to floatArrayOf(0f, 17.8f, 6.2f, 1f, 6.2f, 17.8f),
        )
        BoldGlyph.Speed -> listOf(
            3 to floatArrayOf(0f, 4.552f, 18.5f, 2f, 2.465f, 14.886f, 3.275f, 10.295f, 6.472f, 7.612f, 2f, 9.669f, 4.929f, 14.331f, 4.929f, 17.528f, 7.612f, 2f, 20.725f, 10.295f, 21.535f, 14.886f, 19.448f, 18.5f, 3f),
            0 to floatArrayOf(0f, 4.552f, 18.5f, 2f, 2.465f, 14.886f, 3.275f, 10.295f, 6.472f, 7.612f, 2f, 9.669f, 4.929f, 14.331f, 4.929f, 17.528f, 7.612f, 2f, 20.725f, 10.295f, 21.535f, 14.886f, 19.448f, 18.5f),
            0 to floatArrayOf(0f, 12f, 14.2f, 1f, 16.4f, 9.2f),
            2 to floatArrayOf(0f, 14.1f, 14.2f, 2f, 14.1f, 15.36f, 13.16f, 16.3f, 12f, 16.3f, 2f, 10.84f, 16.3f, 9.9f, 15.36f, 9.9f, 14.2f, 2f, 9.9f, 13.04f, 10.84f, 12.1f, 12f, 12.1f, 2f, 13.16f, 12.1f, 14.1f, 13.04f, 14.1f, 14.2f, 3f),
        )
        BoldGlyph.Speaker -> listOf(
            2 to floatArrayOf(0f, 3.8f, 9.4f, 2f, 3.8f, 8.6f, 4.4f, 8f, 5.2f, 8f, 1f, 7.9f, 8f, 1f, 12.1f, 4.5f, 2f, 12.8f, 3.9f, 13.8f, 4.4f, 13.8f, 5.3f, 1f, 13.8f, 18.7f, 2f, 13.8f, 19.6f, 12.8f, 20.1f, 12.1f, 19.5f, 1f, 7.9f, 16f, 1f, 5.2f, 16f, 2f, 4.4f, 16f, 3.8f, 15.4f, 3.8f, 14.6f, 3f),
            0 to floatArrayOf(0f, 16.209f, 9.325f, 2f, 16.967f, 10.007f, 17.4f, 10.98f, 17.4f, 12f, 2f, 17.4f, 13.02f, 16.967f, 13.993f, 16.209f, 14.675f),
            0 to floatArrayOf(0f, 18.428f, 6.484f, 2f, 20.058f, 7.853f, 21f, 9.872f, 21f, 12f, 2f, 21f, 14.128f, 20.058f, 16.147f, 18.428f, 17.516f),
        )
        BoldGlyph.SpeakerMute -> listOf(
            2 to floatArrayOf(0f, 3.8f, 9.4f, 2f, 3.8f, 8.6f, 4.4f, 8f, 5.2f, 8f, 1f, 7.9f, 8f, 1f, 12.1f, 4.5f, 2f, 12.8f, 3.9f, 13.8f, 4.4f, 13.8f, 5.3f, 1f, 13.8f, 18.7f, 2f, 13.8f, 19.6f, 12.8f, 20.1f, 12.1f, 19.5f, 1f, 7.9f, 16f, 1f, 5.2f, 16f, 2f, 4.4f, 16f, 3.8f, 15.4f, 3.8f, 14.6f, 3f),
            0 to floatArrayOf(0f, 16.6f, 9.4f, 1f, 21.2f, 14.6f),
            0 to floatArrayOf(0f, 21.2f, 9.4f, 1f, 16.6f, 14.6f),
        )
        BoldGlyph.TrimStart -> listOf(
            1 to floatArrayOf(0f, 4.4f, 7.5f, 1f, 7.2f, 7.5f, 2f, 8.305f, 7.5f, 9.2f, 8.395f, 9.2f, 9.5f, 1f, 9.2f, 14.5f, 2f, 9.2f, 15.605f, 8.305f, 16.5f, 7.2f, 16.5f, 1f, 4.4f, 16.5f, 2f, 3.295f, 16.5f, 2.4f, 15.605f, 2.4f, 14.5f, 1f, 2.4f, 9.5f, 2f, 2.4f, 8.395f, 3.295f, 7.5f, 4.4f, 7.5f, 3f),
            2 to floatArrayOf(0f, 16.8f, 7.6f, 1f, 19.6f, 7.6f, 2f, 20.705f, 7.6f, 21.6f, 8.495f, 21.6f, 9.6f, 1f, 21.6f, 14.4f, 2f, 21.6f, 15.505f, 20.705f, 16.4f, 19.6f, 16.4f, 1f, 16.8f, 16.4f, 2f, 15.695f, 16.4f, 14.8f, 15.505f, 14.8f, 14.4f, 1f, 14.8f, 9.6f, 2f, 14.8f, 8.495f, 15.695f, 7.6f, 16.8f, 7.6f, 3f),
            0 to floatArrayOf(0f, 12f, 4.6f, 1f, 12f, 21f),
            2 to floatArrayOf(0f, 9.6f, 2.6f, 1f, 14.4f, 2.6f, 1f, 12f, 5.4f, 3f),
        )
        BoldGlyph.Split -> listOf(
            2 to floatArrayOf(0f, 4.4f, 7.6f, 1f, 7.2f, 7.6f, 2f, 8.305f, 7.6f, 9.2f, 8.495f, 9.2f, 9.6f, 1f, 9.2f, 14.4f, 2f, 9.2f, 15.505f, 8.305f, 16.4f, 7.2f, 16.4f, 1f, 4.4f, 16.4f, 2f, 3.295f, 16.4f, 2.4f, 15.505f, 2.4f, 14.4f, 1f, 2.4f, 9.6f, 2f, 2.4f, 8.495f, 3.295f, 7.6f, 4.4f, 7.6f, 3f),
            2 to floatArrayOf(0f, 16.8f, 7.6f, 1f, 19.6f, 7.6f, 2f, 20.705f, 7.6f, 21.6f, 8.495f, 21.6f, 9.6f, 1f, 21.6f, 14.4f, 2f, 21.6f, 15.505f, 20.705f, 16.4f, 19.6f, 16.4f, 1f, 16.8f, 16.4f, 2f, 15.695f, 16.4f, 14.8f, 15.505f, 14.8f, 14.4f, 1f, 14.8f, 9.6f, 2f, 14.8f, 8.495f, 15.695f, 7.6f, 16.8f, 7.6f, 3f),
            0 to floatArrayOf(0f, 12f, 4.6f, 1f, 12f, 21f),
            2 to floatArrayOf(0f, 9.6f, 2.6f, 1f, 14.4f, 2.6f, 1f, 12f, 5.4f, 3f),
        )
        BoldGlyph.TrimEnd -> listOf(
            1 to floatArrayOf(0f, 19.6f, 7.5f, 1f, 16.8f, 7.5f, 2f, 15.695f, 7.5f, 14.8f, 8.395f, 14.8f, 9.5f, 1f, 14.8f, 14.5f, 2f, 14.8f, 15.605f, 15.695f, 16.5f, 16.8f, 16.5f, 1f, 19.6f, 16.5f, 2f, 20.705f, 16.5f, 21.6f, 15.605f, 21.6f, 14.5f, 1f, 21.6f, 9.5f, 2f, 21.6f, 8.395f, 20.705f, 7.5f, 19.6f, 7.5f, 3f),
            2 to floatArrayOf(0f, 7.2f, 7.6f, 1f, 4.4f, 7.6f, 2f, 3.295f, 7.6f, 2.4f, 8.495f, 2.4f, 9.6f, 1f, 2.4f, 14.4f, 2f, 2.4f, 15.505f, 3.295f, 16.4f, 4.4f, 16.4f, 1f, 7.2f, 16.4f, 2f, 8.305f, 16.4f, 9.2f, 15.505f, 9.2f, 14.4f, 1f, 9.2f, 9.6f, 2f, 9.2f, 8.495f, 8.305f, 7.6f, 7.2f, 7.6f, 3f),
            0 to floatArrayOf(0f, 12f, 4.6f, 1f, 12f, 21f),
            2 to floatArrayOf(0f, 14.4f, 2.6f, 1f, 9.6f, 2.6f, 1f, 12f, 5.4f, 3f),
        )
        BoldGlyph.MoveStart -> listOf(
            0 to floatArrayOf(0f, 3.4f, 4.6f, 1f, 3.4f, 21f),
            2 to floatArrayOf(0f, 1f, 2.6f, 1f, 5.8f, 2.6f, 1f, 3.4f, 5.4f, 3f),
            2 to floatArrayOf(0f, 14.6f, 7.6f, 1f, 19.6f, 7.6f, 2f, 20.705f, 7.6f, 21.6f, 8.495f, 21.6f, 9.6f, 1f, 21.6f, 14.4f, 2f, 21.6f, 15.505f, 20.705f, 16.4f, 19.6f, 16.4f, 1f, 14.6f, 16.4f, 2f, 13.495f, 16.4f, 12.6f, 15.505f, 12.6f, 14.4f, 1f, 12.6f, 9.6f, 2f, 12.6f, 8.495f, 13.495f, 7.6f, 14.6f, 7.6f, 3f),
            0 to floatArrayOf(0f, 10.4f, 12f, 1f, 6.4f, 12f),
            0 to floatArrayOf(0f, 8.7f, 9.6f, 1f, 6.3f, 12f, 1f, 8.7f, 14.4f),
        )
        BoldGlyph.ExtendStart -> listOf(
            0 to floatArrayOf(0f, 3.4f, 4.6f, 1f, 3.4f, 21f),
            2 to floatArrayOf(0f, 1f, 2.6f, 1f, 5.8f, 2.6f, 1f, 3.4f, 5.4f, 3f),
            2 to floatArrayOf(0f, 14.6f, 7.6f, 1f, 19.6f, 7.6f, 2f, 20.705f, 7.6f, 21.6f, 8.495f, 21.6f, 9.6f, 1f, 21.6f, 14.4f, 2f, 21.6f, 15.505f, 20.705f, 16.4f, 19.6f, 16.4f, 1f, 14.6f, 16.4f, 2f, 13.495f, 16.4f, 12.6f, 15.505f, 12.6f, 14.4f, 1f, 12.6f, 9.6f, 2f, 12.6f, 8.495f, 13.495f, 7.6f, 14.6f, 7.6f, 3f),
            1 to floatArrayOf(0f, 12.6f, 7.5f, 1f, 8f, 7.5f, 2f, 6.9f, 7.5f, 6f, 8.4f, 6f, 9.5f, 1f, 6f, 14.5f, 2f, 6f, 15.6f, 6.9f, 16.5f, 8f, 16.5f, 1f, 12.6f, 16.5f),
        )
        BoldGlyph.MoveEnd -> listOf(
            0 to floatArrayOf(0f, 20.6f, 4.6f, 1f, 20.6f, 21f),
            2 to floatArrayOf(0f, 23f, 2.6f, 1f, 18.2f, 2.6f, 1f, 20.6f, 5.4f, 3f),
            2 to floatArrayOf(0f, 9.4f, 7.6f, 1f, 4.4f, 7.6f, 2f, 3.295f, 7.6f, 2.4f, 8.495f, 2.4f, 9.6f, 1f, 2.4f, 14.4f, 2f, 2.4f, 15.505f, 3.295f, 16.4f, 4.4f, 16.4f, 1f, 9.4f, 16.4f, 2f, 10.505f, 16.4f, 11.4f, 15.505f, 11.4f, 14.4f, 1f, 11.4f, 9.6f, 2f, 11.4f, 8.495f, 10.505f, 7.6f, 9.4f, 7.6f, 3f),
            0 to floatArrayOf(0f, 13.6f, 12f, 1f, 17.6f, 12f),
            0 to floatArrayOf(0f, 15.3f, 9.6f, 1f, 17.7f, 12f, 1f, 15.3f, 14.4f),
        )
        BoldGlyph.ExtendEnd -> listOf(
            0 to floatArrayOf(0f, 20.6f, 4.6f, 1f, 20.6f, 21f),
            2 to floatArrayOf(0f, 23f, 2.6f, 1f, 18.2f, 2.6f, 1f, 20.6f, 5.4f, 3f),
            2 to floatArrayOf(0f, 9.4f, 7.6f, 1f, 4.4f, 7.6f, 2f, 3.295f, 7.6f, 2.4f, 8.495f, 2.4f, 9.6f, 1f, 2.4f, 14.4f, 2f, 2.4f, 15.505f, 3.295f, 16.4f, 4.4f, 16.4f, 1f, 9.4f, 16.4f, 2f, 10.505f, 16.4f, 11.4f, 15.505f, 11.4f, 14.4f, 1f, 11.4f, 9.6f, 2f, 11.4f, 8.495f, 10.505f, 7.6f, 9.4f, 7.6f, 3f),
            1 to floatArrayOf(0f, 11.4f, 7.5f, 1f, 16f, 7.5f, 2f, 17.1f, 7.5f, 18f, 8.4f, 18f, 9.5f, 1f, 18f, 14.5f, 2f, 18f, 15.6f, 17.1f, 16.5f, 16f, 16.5f, 1f, 11.4f, 16.5f),
        )
        BoldGlyph.ColorFill -> listOf(
            3 to floatArrayOf(0f, 3.2f, 11.4f, 1f, 18f, 11.4f, 1f, 10.6f, 18.8f, 3f),
            0 to floatArrayOf(0f, 3.2f, 11.4f, 1f, 10.6f, 4f, 1f, 18f, 11.4f, 1f, 10.6f, 18.8f, 3f),
            2 to floatArrayOf(0f, 20.3f, 13f, 2f, 20.3f, 13f, 22.5f, 15.9f, 22.5f, 17.4f, 2f, 22.5f, 18.6f, 21.5f, 19.6f, 20.3f, 19.6f, 2f, 19.1f, 19.6f, 18.1f, 18.6f, 18.1f, 17.4f, 2f, 18.1f, 15.9f, 20.3f, 13f, 20.3f, 13f, 3f),
        )
        BoldGlyph.BorderShadow -> listOf(
            3 to floatArrayOf(0f, 16f, 8.2f, 1f, 18f, 8.2f, 2f, 19.38f, 8.2f, 20.5f, 9.32f, 20.5f, 10.7f, 1f, 20.5f, 18f, 2f, 20.5f, 19.38f, 19.38f, 20.5f, 18f, 20.5f, 1f, 10.7f, 20.5f, 2f, 9.32f, 20.5f, 8.2f, 19.38f, 8.2f, 18f, 1f, 8.2f, 16f, 1f, 13f, 16f, 2f, 14.66f, 16f, 16f, 14.66f, 16f, 13f, 3f),
            3 to floatArrayOf(0f, 16f, 8.2f, 1f, 18f, 8.2f, 2f, 19.38f, 8.2f, 20.5f, 9.32f, 20.5f, 10.7f, 1f, 20.5f, 18f, 2f, 20.5f, 19.38f, 19.38f, 20.5f, 18f, 20.5f, 1f, 10.7f, 20.5f, 2f, 9.32f, 20.5f, 8.2f, 19.38f, 8.2f, 18f, 1f, 8.2f, 16f, 1f, 13f, 16f, 2f, 14.66f, 16f, 16f, 14.66f, 16f, 13f, 3f),
            0 to floatArrayOf(0f, 6.5f, 3.5f, 1f, 13f, 3.5f, 2f, 14.657f, 3.5f, 16f, 4.843f, 16f, 6.5f, 1f, 16f, 13f, 2f, 16f, 14.657f, 14.657f, 16f, 13f, 16f, 1f, 6.5f, 16f, 2f, 4.843f, 16f, 3.5f, 14.657f, 3.5f, 13f, 1f, 3.5f, 6.5f, 2f, 3.5f, 4.843f, 4.843f, 3.5f, 6.5f, 3.5f, 3f),
        )
        BoldGlyph.BlendOpacity -> listOf(
            2 to floatArrayOf(0f, 12f, 20.6f, 2f, 7.25f, 20.6f, 3.4f, 16.75f, 3.4f, 12f, 2f, 3.4f, 7.25f, 7.25f, 3.4f, 12f, 3.4f, 3f),
            3 to floatArrayOf(0f, 12f, 3.4f, 2f, 16.75f, 3.4f, 20.6f, 7.25f, 20.6f, 12f, 2f, 20.6f, 16.75f, 16.75f, 20.6f, 12f, 20.6f, 3f),
            0 to floatArrayOf(0f, 20.6f, 12f, 2f, 20.6f, 16.75f, 16.75f, 20.6f, 12f, 20.6f, 2f, 7.25f, 20.6f, 3.4f, 16.75f, 3.4f, 12f, 2f, 3.4f, 7.25f, 7.25f, 3.4f, 12f, 3.4f, 2f, 16.75f, 3.4f, 20.6f, 7.25f, 20.6f, 12f, 3f),
        )
        BoldGlyph.Mask -> listOf(
            3 to floatArrayOf(0f, 7.7f, 3.5f, 1f, 16.3f, 3.5f, 2f, 18.62f, 3.5f, 20.5f, 5.38f, 20.5f, 7.7f, 1f, 20.5f, 16.3f, 2f, 20.5f, 18.62f, 18.62f, 20.5f, 16.3f, 20.5f, 1f, 7.7f, 20.5f, 2f, 5.38f, 20.5f, 3.5f, 18.62f, 3.5f, 16.3f, 1f, 3.5f, 7.7f, 2f, 3.5f, 5.38f, 5.38f, 3.5f, 7.7f, 3.5f, 3f),
            0 to floatArrayOf(0f, 7.7f, 3.5f, 1f, 16.3f, 3.5f, 2f, 18.62f, 3.5f, 20.5f, 5.38f, 20.5f, 7.7f, 1f, 20.5f, 16.3f, 2f, 20.5f, 18.62f, 18.62f, 20.5f, 16.3f, 20.5f, 1f, 7.7f, 20.5f, 2f, 5.38f, 20.5f, 3.5f, 18.62f, 3.5f, 16.3f, 1f, 3.5f, 7.7f, 2f, 3.5f, 5.38f, 5.38f, 3.5f, 7.7f, 3.5f, 3f),
            2 to floatArrayOf(0f, 16.4f, 12f, 2f, 16.4f, 14.43f, 14.43f, 16.4f, 12f, 16.4f, 2f, 9.57f, 16.4f, 7.6f, 14.43f, 7.6f, 12f, 2f, 7.6f, 9.57f, 9.57f, 7.6f, 12f, 7.6f, 2f, 14.43f, 7.6f, 16.4f, 9.57f, 16.4f, 12f, 3f),
        )
        BoldGlyph.MoveTransform -> listOf(
            0 to floatArrayOf(0f, 12f, 5f, 1f, 12f, 19f),
            0 to floatArrayOf(0f, 5f, 12f, 1f, 19f, 12f),
            2 to floatArrayOf(0f, 12f, 2f, 1f, 15f, 5.6f, 1f, 9f, 5.6f, 3f),
            2 to floatArrayOf(0f, 12f, 22f, 1f, 9f, 18.4f, 1f, 15f, 18.4f, 3f),
            2 to floatArrayOf(0f, 2f, 12f, 1f, 5.6f, 9f, 1f, 5.6f, 15f, 3f),
            2 to floatArrayOf(0f, 22f, 12f, 1f, 18.4f, 15f, 1f, 18.4f, 9f, 3f),
            3 to floatArrayOf(0f, 15.4f, 12f, 2f, 15.4f, 13.878f, 13.878f, 15.4f, 12f, 15.4f, 2f, 10.122f, 15.4f, 8.6f, 13.878f, 8.6f, 12f, 2f, 8.6f, 10.122f, 10.122f, 8.6f, 12f, 8.6f, 2f, 13.878f, 8.6f, 15.4f, 10.122f, 15.4f, 12f, 3f),
        )
        BoldGlyph.MotionSculpt -> listOf(
            4 to floatArrayOf(0f, 3.4f, 20.4f, 2f, 8.6f, 20.4f, 8.4f, 12.6f, 12.6f, 10.8f),
            3 to floatArrayOf(0f, 22.4f, 7.6f, 2f, 22.4f, 10.582f, 19.982f, 13f, 17f, 13f, 2f, 14.018f, 13f, 11.6f, 10.582f, 11.6f, 7.6f, 2f, 11.6f, 4.618f, 14.018f, 2.2f, 17f, 2.2f, 2f, 19.982f, 2.2f, 22.4f, 4.618f, 22.4f, 7.6f, 3f),
            2 to floatArrayOf(0f, 20.4f, 7.6f, 2f, 20.4f, 9.478f, 18.878f, 11f, 17f, 11f, 2f, 15.122f, 11f, 13.6f, 9.478f, 13.6f, 7.6f, 2f, 13.6f, 5.722f, 15.122f, 4.2f, 17f, 4.2f, 2f, 18.878f, 4.2f, 20.4f, 5.722f, 20.4f, 7.6f, 3f),
        )
        BoldGlyph.EditText -> listOf(
            0 to floatArrayOf(0f, 3.8f, 7.2f, 1f, 3.8f, 5f, 1f, 15.6f, 5f, 1f, 15.6f, 7.2f),
            0 to floatArrayOf(0f, 9.7f, 5f, 1f, 9.7f, 19.4f),
            0 to floatArrayOf(0f, 7.4f, 19.4f, 1f, 12f, 19.4f),
            0 to floatArrayOf(0f, 19.6f, 6.4f, 1f, 19.6f, 19.6f),
            0 to floatArrayOf(0f, 17.6f, 5f, 2f, 18.7f, 5f, 19.6f, 5.6f, 19.6f, 6.4f, 2f, 19.6f, 5.6f, 20.5f, 5f, 21.6f, 5f),
            0 to floatArrayOf(0f, 17.6f, 21f, 2f, 18.7f, 21f, 19.6f, 20.4f, 19.6f, 19.6f, 2f, 19.6f, 20.4f, 20.5f, 21f, 21.6f, 21f),
        )
        BoldGlyph.EditPoints -> listOf(
            0 to floatArrayOf(0f, 4.5f, 18.5f, 2f, 9f, 5f, 15f, 19f, 19.5f, 5.5f),
            0 to floatArrayOf(0f, 12f, 12f, 1f, 16.6f, 9.2f),
            2 to floatArrayOf(0f, 3.4f, 16.3f, 1f, 5.6f, 16.3f, 2f, 6.208f, 16.3f, 6.7f, 16.792f, 6.7f, 17.4f, 1f, 6.7f, 19.6f, 2f, 6.7f, 20.208f, 6.208f, 20.7f, 5.6f, 20.7f, 1f, 3.4f, 20.7f, 2f, 2.792f, 20.7f, 2.3f, 20.208f, 2.3f, 19.6f, 1f, 2.3f, 17.4f, 2f, 2.3f, 16.792f, 2.792f, 16.3f, 3.4f, 16.3f, 3f),
            2 to floatArrayOf(0f, 18.4f, 3.3f, 1f, 20.6f, 3.3f, 2f, 21.208f, 3.3f, 21.7f, 3.792f, 21.7f, 4.4f, 1f, 21.7f, 6.6f, 2f, 21.7f, 7.208f, 21.208f, 7.7f, 20.6f, 7.7f, 1f, 18.4f, 7.7f, 2f, 17.792f, 7.7f, 17.3f, 7.208f, 17.3f, 6.6f, 1f, 17.3f, 4.4f, 2f, 17.3f, 3.792f, 17.792f, 3.3f, 18.4f, 3.3f, 3f),
            2 to floatArrayOf(0f, 14.2f, 12f, 2f, 14.2f, 13.215f, 13.215f, 14.2f, 12f, 14.2f, 2f, 10.785f, 14.2f, 9.8f, 13.215f, 9.8f, 12f, 2f, 9.8f, 10.785f, 10.785f, 9.8f, 12f, 9.8f, 2f, 13.215f, 9.8f, 14.2f, 10.785f, 14.2f, 12f, 3f),
            2 to floatArrayOf(0f, 18.5f, 8.8f, 2f, 18.5f, 9.518f, 17.918f, 10.1f, 17.2f, 10.1f, 2f, 16.482f, 10.1f, 15.9f, 9.518f, 15.9f, 8.8f, 2f, 15.9f, 8.082f, 16.482f, 7.5f, 17.2f, 7.5f, 2f, 17.918f, 7.5f, 18.5f, 8.082f, 18.5f, 8.8f, 3f),
        )
        BoldGlyph.EditDrawing -> listOf(
            3 to floatArrayOf(0f, 14.8f, 4.4f, 1f, 19.6f, 9.2f, 1f, 9.2f, 19.6f, 1f, 3.6f, 20.4f, 1f, 4.4f, 14.8f, 3f),
            0 to floatArrayOf(0f, 14.8f, 4.4f, 1f, 19.6f, 9.2f, 1f, 9.2f, 19.6f, 1f, 3.6f, 20.4f, 1f, 4.4f, 14.8f, 3f),
            0 to floatArrayOf(0f, 12.8f, 6.4f, 1f, 17.6f, 11.2f),
        )
        BoldGlyph.EditShape -> listOf(
            3 to floatArrayOf(0f, 20.8f, 15.4f, 2f, 20.8f, 18.382f, 18.382f, 20.8f, 15.4f, 20.8f, 2f, 12.418f, 20.8f, 10f, 18.382f, 10f, 15.4f, 2f, 10f, 12.418f, 12.418f, 10f, 15.4f, 10f, 2f, 18.382f, 10f, 20.8f, 12.418f, 20.8f, 15.4f, 3f),
            0 to floatArrayOf(0f, 20.8f, 15.4f, 2f, 20.8f, 18.382f, 18.382f, 20.8f, 15.4f, 20.8f, 2f, 12.418f, 20.8f, 10f, 18.382f, 10f, 15.4f, 2f, 10f, 12.418f, 12.418f, 10f, 15.4f, 10f, 2f, 18.382f, 10f, 20.8f, 12.418f, 20.8f, 15.4f, 3f),
            0 to floatArrayOf(0f, 5.8f, 3.4f, 1f, 11.6f, 3.4f, 2f, 12.925f, 3.4f, 14f, 4.475f, 14f, 5.8f, 1f, 14f, 11.6f, 2f, 14f, 12.925f, 12.925f, 14f, 11.6f, 14f, 1f, 5.8f, 14f, 2f, 4.475f, 14f, 3.4f, 12.925f, 3.4f, 11.6f, 1f, 3.4f, 5.8f, 2f, 3.4f, 4.475f, 4.475f, 3.4f, 5.8f, 3.4f, 3f),
        )
        BoldGlyph.Group -> listOf(
            3 to floatArrayOf(0f, 12f, 3.4f, 1f, 20.6f, 8f, 1f, 12f, 12.6f, 1f, 3.4f, 8f, 3f),
            0 to floatArrayOf(0f, 12f, 3.4f, 1f, 20.6f, 8f, 1f, 12f, 12.6f, 1f, 3.4f, 8f, 3f),
            0 to floatArrayOf(0f, 3.4f, 12.2f, 1f, 12f, 16.8f, 1f, 20.6f, 12.2f),
            0 to floatArrayOf(0f, 3.4f, 16.2f, 1f, 12f, 20.8f, 1f, 20.6f, 16.2f),
        )
        BoldGlyph.Camera -> listOf(
            0 to floatArrayOf(0f, 5.5f, 6.6f, 1f, 18.5f, 6.6f, 2f, 20.157f, 6.6f, 21.5f, 7.943f, 21.5f, 9.6f, 1f, 21.5f, 17f, 2f, 21.5f, 18.657f, 20.157f, 20f, 18.5f, 20f, 1f, 5.5f, 20f, 2f, 3.843f, 20f, 2.5f, 18.657f, 2.5f, 17f, 1f, 2.5f, 9.6f, 2f, 2.5f, 7.943f, 3.843f, 6.6f, 5.5f, 6.6f, 3f),
            0 to floatArrayOf(0f, 8f, 6.6f, 1f, 9.3f, 4.4f, 1f, 14.7f, 4.4f, 1f, 16f, 6.6f),
            3 to floatArrayOf(0f, 16f, 13.3f, 2f, 16f, 15.509f, 14.209f, 17.3f, 12f, 17.3f, 2f, 9.791f, 17.3f, 8f, 15.509f, 8f, 13.3f, 2f, 8f, 11.091f, 9.791f, 9.3f, 12f, 9.3f, 2f, 14.209f, 9.3f, 16f, 11.091f, 16f, 13.3f, 3f),
            0 to floatArrayOf(0f, 16f, 13.3f, 2f, 16f, 15.509f, 14.209f, 17.3f, 12f, 17.3f, 2f, 9.791f, 17.3f, 8f, 15.509f, 8f, 13.3f, 2f, 8f, 11.091f, 9.791f, 9.3f, 12f, 9.3f, 2f, 14.209f, 9.3f, 16f, 11.091f, 16f, 13.3f, 3f),
            2 to floatArrayOf(0f, 19.2f, 9.6f, 2f, 19.2f, 10.208f, 18.708f, 10.7f, 18.1f, 10.7f, 2f, 17.492f, 10.7f, 17f, 10.208f, 17f, 9.6f, 2f, 17f, 8.992f, 17.492f, 8.5f, 18.1f, 8.5f, 2f, 18.708f, 8.5f, 19.2f, 8.992f, 19.2f, 9.6f, 3f),
        )
        BoldGlyph.Light -> listOf(
            3 to floatArrayOf(0f, 7.475f, 13.925f, 2f, 4.975f, 11.426f, 4.975f, 7.374f, 7.475f, 4.875f, 2f, 9.974f, 2.375f, 14.026f, 2.375f, 16.525f, 4.875f, 2f, 19.025f, 7.374f, 19.025f, 11.426f, 16.525f, 13.925f, 1f, 14.8f, 16.6f, 1f, 9.2f, 16.6f, 3f),
            0 to floatArrayOf(0f, 7.475f, 13.925f, 2f, 4.975f, 11.426f, 4.975f, 7.374f, 7.475f, 4.875f, 2f, 9.974f, 2.375f, 14.026f, 2.375f, 16.525f, 4.875f, 2f, 19.025f, 7.374f, 19.025f, 11.426f, 16.525f, 13.925f, 1f, 14.8f, 16.6f, 1f, 9.2f, 16.6f, 3f),
            0 to floatArrayOf(0f, 9.4f, 19.3f, 1f, 14.6f, 19.3f),
            0 to floatArrayOf(0f, 10.4f, 21.6f, 1f, 13.6f, 21.6f),
        )
        BoldGlyph.Particles -> listOf(
            2 to floatArrayOf(0f, 12.4f, 7.4f, 2f, 12.848f, 9.752f, 14.248f, 11.152f, 16.6f, 11.6f, 2f, 14.248f, 12.048f, 12.848f, 13.448f, 12.4f, 15.8f, 2f, 11.952f, 13.448f, 10.552f, 12.048f, 8.2f, 11.6f, 2f, 10.552f, 11.152f, 11.952f, 9.752f, 12.4f, 7.4f, 3f),
            2 to floatArrayOf(0f, 7.8f, 6.4f, 2f, 7.8f, 7.615f, 6.815f, 8.6f, 5.6f, 8.6f, 2f, 4.385f, 8.6f, 3.4f, 7.615f, 3.4f, 6.4f, 2f, 3.4f, 5.185f, 4.385f, 4.2f, 5.6f, 4.2f, 2f, 6.815f, 4.2f, 7.8f, 5.185f, 7.8f, 6.4f, 3f),
            2 to floatArrayOf(0f, 20.1f, 5.2f, 2f, 20.1f, 6.028f, 19.428f, 6.7f, 18.6f, 6.7f, 2f, 17.772f, 6.7f, 17.1f, 6.028f, 17.1f, 5.2f, 2f, 17.1f, 4.372f, 17.772f, 3.7f, 18.6f, 3.7f, 2f, 19.428f, 3.7f, 20.1f, 4.372f, 20.1f, 5.2f, 3f),
            2 to floatArrayOf(0f, 21.4f, 16.6f, 2f, 21.4f, 17.925f, 20.325f, 19f, 19f, 19f, 2f, 17.675f, 19f, 16.6f, 17.925f, 16.6f, 16.6f, 2f, 16.6f, 15.275f, 17.675f, 14.2f, 19f, 14.2f, 2f, 20.325f, 14.2f, 21.4f, 15.275f, 21.4f, 16.6f, 3f),
            2 to floatArrayOf(0f, 9.2f, 18.4f, 2f, 9.2f, 19.284f, 8.484f, 20f, 7.6f, 20f, 2f, 6.716f, 20f, 6f, 19.284f, 6f, 18.4f, 2f, 6f, 17.516f, 6.716f, 16.8f, 7.6f, 16.8f, 2f, 8.484f, 16.8f, 9.2f, 17.516f, 9.2f, 18.4f, 3f),
            2 to floatArrayOf(0f, 4.9f, 13f, 2f, 4.9f, 13.608f, 4.408f, 14.1f, 3.8f, 14.1f, 2f, 3.192f, 14.1f, 2.7f, 13.608f, 2.7f, 13f, 2f, 2.7f, 12.392f, 3.192f, 11.9f, 3.8f, 11.9f, 2f, 4.408f, 11.9f, 4.9f, 12.392f, 4.9f, 13f, 3f),
        )
        BoldGlyph.Material -> listOf(
            3 to floatArrayOf(0f, 12f, 2.8f, 1f, 20.2f, 7.4f, 1f, 12f, 12f, 1f, 3.8f, 7.4f, 3f),
            0 to floatArrayOf(0f, 12f, 2.8f, 1f, 20.2f, 7.4f, 1f, 20.2f, 16.6f, 1f, 12f, 21.2f, 1f, 3.8f, 16.6f, 1f, 3.8f, 7.4f, 3f),
            0 to floatArrayOf(0f, 3.8f, 7.4f, 1f, 12f, 12f, 1f, 20.2f, 7.4f),
            0 to floatArrayOf(0f, 12f, 12f, 1f, 12f, 21.2f),
        )
        BoldGlyph.Presets -> listOf(
            0 to floatArrayOf(0f, 3.8f, 20.2f, 1f, 13f, 11f),
            2 to floatArrayOf(0f, 16.6f, 2.8f, 2f, 17.091f, 5.376f, 18.624f, 6.909f, 21.2f, 7.4f, 2f, 18.624f, 7.891f, 17.091f, 9.424f, 16.6f, 12f, 2f, 16.109f, 9.424f, 14.576f, 7.891f, 12f, 7.4f, 2f, 14.576f, 6.909f, 16.109f, 5.376f, 16.6f, 2.8f, 3f),
            2 to floatArrayOf(0f, 7.6f, 2.3f, 2f, 7.845f, 3.588f, 8.612f, 4.355f, 9.9f, 4.6f, 2f, 8.612f, 4.845f, 7.845f, 5.612f, 7.6f, 6.9f, 2f, 7.355f, 5.612f, 6.588f, 4.845f, 5.3f, 4.6f, 2f, 6.588f, 4.355f, 7.355f, 3.588f, 7.6f, 2.3f, 3f),
            2 to floatArrayOf(0f, 20.2f, 13.4f, 2f, 20.413f, 14.52f, 21.08f, 15.187f, 22.2f, 15.4f, 2f, 21.08f, 15.613f, 20.413f, 16.28f, 20.2f, 17.4f, 2f, 19.987f, 16.28f, 19.32f, 15.613f, 18.2f, 15.4f, 2f, 19.32f, 15.187f, 19.987f, 14.52f, 20.2f, 13.4f, 3f),
        )
        BoldGlyph.Effects -> listOf(
            3 to floatArrayOf(0f, 9.8f, 5.6f, 2f, 10.813f, 9.653f, 13.347f, 12.187f, 17.4f, 13.2f, 2f, 13.347f, 14.213f, 10.813f, 16.747f, 9.8f, 20.8f, 2f, 8.787f, 16.747f, 6.253f, 14.213f, 2.2f, 13.2f, 2f, 6.253f, 12.187f, 8.787f, 9.653f, 9.8f, 5.6f, 3f),
            0 to floatArrayOf(0f, 9.8f, 5.6f, 2f, 10.813f, 9.653f, 13.347f, 12.187f, 17.4f, 13.2f, 2f, 13.347f, 14.213f, 10.813f, 16.747f, 9.8f, 20.8f, 2f, 8.787f, 16.747f, 6.253f, 14.213f, 2.2f, 13.2f, 2f, 6.253f, 12.187f, 8.787f, 9.653f, 9.8f, 5.6f, 3f),
            2 to floatArrayOf(0f, 18.4f, 2f, 2f, 18.784f, 4.016f, 19.984f, 5.216f, 22f, 5.6f, 2f, 19.984f, 5.984f, 18.784f, 7.184f, 18.4f, 9.2f, 2f, 18.016f, 7.184f, 16.816f, 5.984f, 14.8f, 5.6f, 2f, 16.816f, 5.216f, 18.016f, 4.016f, 18.4f, 2f, 3f),
            2 to floatArrayOf(0f, 19f, 15.1f, 2f, 19.245f, 16.388f, 20.012f, 17.155f, 21.3f, 17.4f, 2f, 20.012f, 17.645f, 19.245f, 18.412f, 19f, 19.7f, 2f, 18.755f, 18.412f, 17.988f, 17.645f, 16.7f, 17.4f, 2f, 17.988f, 17.155f, 18.755f, 16.388f, 19f, 15.1f, 3f),
        )
        BoldGlyph.CutTransition -> listOf(
            3 to floatArrayOf(0f, 10.2f, 19f, 1f, 6f, 19f, 2f, 4.34f, 19f, 3f, 17.66f, 3f, 16f, 1f, 3f, 8f, 2f, 3f, 6.34f, 4.34f, 5f, 6f, 5f, 1f, 13.8f, 5f, 3f),
            0 to floatArrayOf(0f, 6f, 5f, 1f, 18f, 5f, 2f, 19.657f, 5f, 21f, 6.343f, 21f, 8f, 1f, 21f, 16f, 2f, 21f, 17.657f, 19.657f, 19f, 18f, 19f, 1f, 6f, 19f, 2f, 4.343f, 19f, 3f, 17.657f, 3f, 16f, 1f, 3f, 8f, 2f, 3f, 6.343f, 4.343f, 5f, 6f, 5f, 3f),
            0 to floatArrayOf(0f, 13.8f, 5f, 1f, 10.2f, 19f),
        )
        BoldGlyph.Ungroup -> listOf(
            3 to floatArrayOf(0f, 5.2f, 3.2f, 1f, 8.8f, 3.2f, 2f, 9.905f, 3.2f, 10.8f, 4.095f, 10.8f, 5.2f, 1f, 10.8f, 8.8f, 2f, 10.8f, 9.905f, 9.905f, 10.8f, 8.8f, 10.8f, 1f, 5.2f, 10.8f, 2f, 4.095f, 10.8f, 3.2f, 9.905f, 3.2f, 8.8f, 1f, 3.2f, 5.2f, 2f, 3.2f, 4.095f, 4.095f, 3.2f, 5.2f, 3.2f, 3f),
            0 to floatArrayOf(0f, 5.2f, 3.2f, 1f, 8.8f, 3.2f, 2f, 9.905f, 3.2f, 10.8f, 4.095f, 10.8f, 5.2f, 1f, 10.8f, 8.8f, 2f, 10.8f, 9.905f, 9.905f, 10.8f, 8.8f, 10.8f, 1f, 5.2f, 10.8f, 2f, 4.095f, 10.8f, 3.2f, 9.905f, 3.2f, 8.8f, 1f, 3.2f, 5.2f, 2f, 3.2f, 4.095f, 4.095f, 3.2f, 5.2f, 3.2f, 3f),
            0 to floatArrayOf(0f, 15.2f, 3.2f, 1f, 18.8f, 3.2f, 2f, 19.905f, 3.2f, 20.8f, 4.095f, 20.8f, 5.2f, 1f, 20.8f, 8.8f, 2f, 20.8f, 9.905f, 19.905f, 10.8f, 18.8f, 10.8f, 1f, 15.2f, 10.8f, 2f, 14.095f, 10.8f, 13.2f, 9.905f, 13.2f, 8.8f, 1f, 13.2f, 5.2f, 2f, 13.2f, 4.095f, 14.095f, 3.2f, 15.2f, 3.2f, 3f),
            0 to floatArrayOf(0f, 5.2f, 13.2f, 1f, 8.8f, 13.2f, 2f, 9.905f, 13.2f, 10.8f, 14.095f, 10.8f, 15.2f, 1f, 10.8f, 18.8f, 2f, 10.8f, 19.905f, 9.905f, 20.8f, 8.8f, 20.8f, 1f, 5.2f, 20.8f, 2f, 4.095f, 20.8f, 3.2f, 19.905f, 3.2f, 18.8f, 1f, 3.2f, 15.2f, 2f, 3.2f, 14.095f, 4.095f, 13.2f, 5.2f, 13.2f, 3f),
            0 to floatArrayOf(0f, 15.2f, 13.2f, 1f, 18.8f, 13.2f, 2f, 19.905f, 13.2f, 20.8f, 14.095f, 20.8f, 15.2f, 1f, 20.8f, 18.8f, 2f, 20.8f, 19.905f, 19.905f, 20.8f, 18.8f, 20.8f, 1f, 15.2f, 20.8f, 2f, 14.095f, 20.8f, 13.2f, 19.905f, 13.2f, 18.8f, 1f, 13.2f, 15.2f, 2f, 13.2f, 14.095f, 14.095f, 13.2f, 15.2f, 13.2f, 3f),
        )
    }
}
