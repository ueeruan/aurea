package com.aurea.aurea.ui.theme

import androidx.compose.foundation.background
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.aurea.aurea.config.UiV2
import com.aurea.aurea.ui.platform.PlatformFeatures

/**
 * O visual próprio do AUREA (31/12/2026), por cima da interface de sempre: nada muda de lugar.
 * Três formas saem da logo: o TUBO (degradê azul com a borda de baixo escura), a BOLINHA (luz no
 * alto à direita) e a FOLHA (dois cantos opostos bem redondos). As cores saem do tema.
 * O Aurea PC mantém a moldura dele. Par no iOS: `AureaSkin.swift`.
 */
object AureaSkin {
    val on: Boolean get() = UiV2.ligada && !PlatformFeatures.desktopAe

    /**
     * A cor do tubo, da bolinha e do play: a marca do tema. Sobre ela o texto é sempre branco, então
     * uma marca clara (Old Aurea, temas personalizados) escurece até o branco ficar legível.
     */
    val brand: Color get() = underWhite(AureaColors.Brand)

    private fun underWhite(c: Color): Color {
        var out = c
        var dark = 0f
        while (1.05f / (out.luminance() + 0.05f) < 3.2f && dark < 0.6f) {
            dark += 0.05f
            out = lerp(c, Color.Black, dark)
        }
        return out
    }

    /** A folha solta. Em tema em que o painel tem a cor do fundo ela clareia um pouco, para aparecer. */
    val panel: Color
        get() = if (near(AureaColors.EditorPanel, AureaColors.EditorCanvas)) lerp(AureaColors.EditorCanvas, AureaColors.Text, 0.045f) else AureaColors.EditorPanel

    private fun near(a: Color, b: Color): Boolean =
        kotlin.math.abs(a.red - b.red) + kotlin.math.abs(a.green - b.green) + kotlin.math.abs(a.blue - b.blue) < 0.06f

    /** O tubo da logo, de cima para baixo. */
    fun tube(brand: Color = this.brand): Brush = Brush.verticalGradient(*tubeStops(brand))

    fun tube(top: Float, bottom: Float, brand: Color = this.brand): Brush =
        Brush.verticalGradient(*tubeStops(brand), startY = top, endY = bottom)

    private fun tubeStops(brand: Color) = arrayOf(
        0f to lerp(brand, Color.White, 0.32f), 0.3f to brand, 0.62f to brand,
        0.93f to lerp(brand, Color.Black, 0.5f), 1f to brand,
    )

    /** A bolinha cheia (o "+" do Início). */
    fun ballBrush(size: Float, c: Color = brand): Brush =
        BoldIconData.ballBrush(Rect(0f, 0f, size, size), c)

    /** O play: azul chapado, entre a marca e o destaque. */
    val play: Color get() = underWhite(lerp(AureaColors.Brand, AureaColors.Accent, 0.24f))

    val PlayShape: Shape = RoundedCornerShape(topStart = 13.dp, topEnd = 5.dp, bottomEnd = 14.dp, bottomStart = 5.dp)
    val Capsule: Shape = CircleShape
    val Sheet: Shape = RoundedCornerShape(24.dp)
    val Well: Shape = RoundedCornerShape(18.dp)
    val Tile: Shape = RoundedCornerShape(15.dp)

    /** Raio de cartão e campo: o do visual novo, ou o de sempre no PC. */
    fun radius(old: Dp, new: Dp = 14.dp): Dp = if (on) new else old

    /** Fundo dos blocos (ferramentas, trilhos, campos). */
    val tile: Color get() = panel.let { if (near(AureaColors.ChipHigh, it)) lerp(it, AureaColors.Text, 0.07f) else AureaColors.ChipHigh }
    val well: Color get() = AureaColors.FieldFilled

    /** A folha das camadas: alto à esquerda e baixo à direita bem redondos. */
    fun leafRadii(width: Float, height: Float, density: Float): Pair<Float, Float> {
        val limit = minOf(width, height).coerceAtLeast(0f) / 2f
        return minOf(LEAF_BIG * density, limit) to minOf(LEAF_SMALL * density, limit)
    }

    fun leafInto(path: Path, l: Float, t: Float, r: Float, b: Float, density: Float) {
        val (big, small) = leafRadii(r - l, b - t, density)
        path.reset()
        path.addRoundRect(RoundRect(l, t, r, b,
            topLeftCornerRadius = CornerRadius(big), topRightCornerRadius = CornerRadius(small),
            bottomRightCornerRadius = CornerRadius(big), bottomLeftCornerRadius = CornerRadius(small)))
    }

    const val LEAF_BIG = 11f
    const val LEAF_SMALL = 4f
}

/** Fundo em tubo. */
fun Modifier.aureaTube(shape: Shape = AureaSkin.Capsule): Modifier = clip(shape).background(AureaSkin.tube())

/** Fundo da aba/escolha: ligada em tubo; desligada em [idle]. */
fun Modifier.aureaPick(on: Boolean, shape: Shape, idle: Color = Color.Transparent): Modifier =
    clip(shape).then(if (on) Modifier.background(AureaSkin.tube()) else Modifier.background(idle))
