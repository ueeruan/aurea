package com.aurea.aurea.cut

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.graphics.drawscope.translate
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.graphics.vector.PathParser

/**
 * Os ícones do AUREACUT: desenho próprio, traço de 1,7 numa grade 24×24, com
 * cantos redondos. A mesma tabela está em CutIcons.swift.
 */
internal enum class CutIcon(val data: String, val filled: Boolean = false) {
    Close("M6 6L18 18M18 6L6 18"),
    Back("M14.5 5L7.5 12L14.5 19"),
    Check("M4.5 12.5L10 18L19.5 7"),
    Plus("M12 5V19M5 12H19"),
    Minus("M5 12H19"),
    Play("M8 5.2C8 4.3 9 3.8 9.7 4.3L18.9 10.9C19.6 11.4 19.6 12.6 18.9 13.1L9.7 19.7C9 20.2 8 19.7 8 18.8Z", true),
    Pause("M7 5H9.5V19H7ZM14.5 5H17V19H14.5Z", true),
    Undo("M8 5L4 9L8 13M4 9H14.5A5.5 5.5 0 0 1 14.5 20H9"),
    Redo("M16 5L20 9L16 13M20 9H9.5A5.5 5.5 0 0 0 9.5 20H15"),
    Full("M9 4H4V9M15 4H20V9M20 15V20H15M4 15V20H9"),
    Shrink("M4 9H9V4M20 9H15V4M15 20V15H20M9 20V15H4"),
    Settings("M4 7H13M17 7H20M4 17H7M11 17H20M15 5A2 2 0 1 0 15 9A2 2 0 1 0 15 5M9 15A2 2 0 1 0 9 19A2 2 0 1 0 9 15"),
    Export("M12 15V4M8 8L12 4L16 8M5 14V18A2 2 0 0 0 7 20H17A2 2 0 0 0 19 18V14"),
    Key("M12 4L20 12L12 20L4 12Z"),
    KeyFull("M12 4L20 12L12 20L4 12Z", true),
    Scissors("M8.4 15.6L19 5M8.4 8.4L19 19M6 3.5A2.5 2.5 0 1 0 6 8.5A2.5 2.5 0 1 0 6 3.5M6 15.5A2.5 2.5 0 1 0 6 20.5A2.5 2.5 0 1 0 6 15.5"),
    Music("M9 17.5V6L19 4V15.5M9 17.5A2.5 2.5 0 1 1 4 17.5A2.5 2.5 0 1 1 9 17.5M19 15.5A2.5 2.5 0 1 1 14 15.5A2.5 2.5 0 1 1 19 15.5"),
    Text("M5 8V5H19V8M12 5V19M9 19H15"),
    Sticker("M20 12A8 8 0 1 0 12 20L20 12M20 12H16A4 4 0 0 0 12 16V20M9 9.5V10M14.5 9.5V10"),
    Overlay("M4 5H15V14H4ZM18 9H20V19H9V17"),
    Effects("M12 3L13.8 9.2L20 11L13.8 12.8L12 19L10.2 12.8L4 11L10.2 9.2ZM19 3.5V7M17.2 5.2H20.8M18.5 17V20M17 18.5H20"),
    Captions("M4 6H20V18H4ZM7 12H11M7 15H15M14 12H17"),
    Filter("M12 4A5 5 0 1 0 12 14A5 5 0 1 0 12 4M8.5 10A5 5 0 1 0 8.5 20A5 5 0 1 0 8.5 10M15.5 10A5 5 0 1 0 15.5 20A5 5 0 1 0 15.5 10"),
    Adjust("M6 4V9M6 13V20M4 11H8M12 4V13M12 17V20M10 15H14M18 4V7M18 11V20M16 9H20"),
    Ratio("M5 8V5H8M16 5H19V8M19 16V19H16M8 19H5V16M9 9H15V15H9Z"),
    Background("M4 4H20V20H4ZM4 12L12 4M4 20L20 4M12 20L20 12"),
    Speed("M4.5 17A9 9 0 1 1 19.5 17M12 14L16.5 9M12 12.5A1.5 1.5 0 1 0 12 15.5A1.5 1.5 0 1 0 12 12.5"),
    Volume("M4 9.5H7L12 5.5V18.5L7 14.5H4ZM15.5 9.5A4 4 0 0 1 15.5 14.5M18 7A8 8 0 0 1 18 17"),
    Muted("M4 9.5H7L12 5.5V18.5L7 14.5H4ZM15.5 9.5L20.5 14.5M20.5 9.5L15.5 14.5"),
    Trash("M5 7H19M9.5 7V4.5H14.5V7M6.5 7L7.5 19.5H16.5L17.5 7M10.5 11V16M13.5 11V16"),
    Animation("M4 16C7 6 10 6 12 12S17 18 20 8M4 20H20"),
    Mask("M4 4H20V20H4ZM12 7.5A4.5 4.5 0 1 0 12 16.5A4.5 4.5 0 1 0 12 7.5"),
    Cutout("M12 5A3.2 3.2 0 1 0 12 11.4A3.2 3.2 0 1 0 12 5M6 20C6 16 8.5 14 12 14S18 16 18 20M3 8V4H7M17 4H21V8"),
    Chroma("M15.5 4.5L19.5 8.5L10 18L5 19L6 14ZM13 7L17 11"),
    Crop("M7 3V17H21M3 7H17V21"),
    Move("M12 3V21M3 12H21M9 6L12 3L15 6M9 18L12 21L15 18M6 9L3 12L6 15M18 9L21 12L18 15"),
    Opacity("M12 3.5C16 8 18 11 18 14A6 6 0 0 1 6 14C6 11 8 8 12 3.5ZM6.5 15H17.5"),
    Replace("M4 9H17M13.5 5.5L17 9L13.5 12.5M20 15H7M10.5 11.5L7 15L10.5 18.5"),
    Copy("M9 9H20V20H9ZM5 15H4V4H15V5"),
    Freeze("M12 3V21M4.2 7.5L19.8 16.5M19.8 7.5L4.2 16.5M9.5 4.5L12 7L14.5 4.5M9.5 19.5L12 17L14.5 19.5"),
    Reverse("M11 6L4 12L11 18V6M20 6L13 12L20 18V6"),
    Detach("M4 6H14V13H4ZM17 20V11L21 10M17 20A2 2 0 1 1 13 20A2 2 0 1 1 17 20M7 17H9"),
    ToOverlay("M4 13H20V20H4ZM12 10V3M8.5 6.5L12 3L15.5 6.5"),
    ToMain("M4 13H20V20H4ZM12 3V10M8.5 6.5L12 10L15.5 6.5"),
    Blur("M10 6A6 6 0 1 0 10 18A6 6 0 1 0 10 6M14 6A6 6 0 0 1 14 18M18 7.5A7 7 0 0 1 18 16.5"),
    Voice("M12 4A2.8 2.8 0 0 1 14.8 6.8V11.5A2.8 2.8 0 0 1 9.2 11.5V6.8A2.8 2.8 0 0 1 12 4ZM6 11.5A6 6 0 0 0 18 11.5M12 17.5V20.5"),
    Beats("M4 14V10M8 18V6M12 15V9M16 20V4M20 14V10"),
    Fade("M4 19L12 6H20M4 19H20"),
    Edit("M5 19L6 14.5L15.5 5L19 8.5L9.5 18ZM13 7.5L16.5 11"),
    Style("M5 19L10.5 5H13.5L19 19M7.5 14H16.5"),
    Link("M10 14L14 10M9 10.5L6.5 13A3.3 3.3 0 0 0 11 17.5L13.5 15M15 13.5L17.5 11A3.3 3.3 0 0 0 13 6.5L10.5 9"),
    Magnet("M5 5V12A7 7 0 0 0 19 12V5H15V12A3 3 0 0 1 9 12V5ZM5 8H9M15 8H19"),
    Rotate("M19 12A7 7 0 1 1 16.5 6.6M19 4V8H15"),
    FlipH("M12 4V20M9 7L4 17H9ZM15 7L20 17H15Z"),
    FlipV("M4 12H20M7 9L17 4V9ZM7 15L17 20V15Z"),
    Search("M10.5 4A6.5 6.5 0 1 0 10.5 17A6.5 6.5 0 1 0 10.5 4M15.5 15.5L20 20"),
    Film("M4 5H20V19H4ZM8 5V19M16 5V19M4 9.5H8M4 14.5H8M16 9.5H20M16 14.5H20"),
    Photo("M4 5H20V19H4ZM4 16L9 11L13 15L15.5 12.5L20 17M15.5 8V8.5"),
    Folder("M4 6H10L12 8H20V18H4Z"),
    Record("M12 5A7 7 0 1 0 12 19A7 7 0 1 0 12 5", true),
    Reset("M5 12A7 7 0 1 0 7.5 6.6M5 4V8H9"),
    Eye("M3 12C6 7.5 9 6 12 6S18 7.5 21 12C18 16.5 15 18 12 18S6 16.5 3 12ZM12 9.5A2.5 2.5 0 1 0 12 14.5A2.5 2.5 0 1 0 12 9.5"),
    EyeOff("M3 12C6 7.5 9 6 12 6S18 7.5 21 12C18 16.5 15 18 12 18S6 16.5 3 12ZM5 4L19 20"),
    Transition("M4 6L11 12L4 18ZM20 6L13 12L20 18Z"),
    Layout("M4 5H20V19H4ZM4 12H20M12 5V12"),
    Up("M6 14.5L12 8.5L18 14.5"),
    Down("M6 9.5L12 15.5L18 9.5"),
    Diamond3D("M12 3L20 7.5V16.5L12 21L4 16.5V7.5ZM4 7.5L12 12L20 7.5M12 12V21");

    val path: Path by lazy(LazyThreadSafetyMode.NONE) { PathParser().parsePathString(data).toPath() }
}

private val cutStroke = Stroke(1.7f, cap = StrokeCap.Round, join = StrokeJoin.Round)

internal fun DrawScope.drawCutIcon(icon: CutIcon, at: Offset, size: Float, color: Color) {
    val k = size / 24f
    translate(at.x, at.y) {
        scale(k, k, pivot = Offset.Zero) {
            if (icon.filled) drawPath(icon.path, color) else drawPath(icon.path, color, style = cutStroke)
        }
    }
}

@Composable
internal fun CutGlyph(icon: CutIcon, color: Color, size: Dp = 24.dp, modifier: Modifier = Modifier) {
    Canvas(modifier.size(size)) { drawCutIcon(icon, Offset.Zero, this.size.width, color) }
}
