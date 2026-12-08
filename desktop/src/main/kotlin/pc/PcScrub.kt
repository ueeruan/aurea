package com.aurea.pc

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerIcon
import androidx.compose.ui.input.pointer.isPrimaryPressed
import androidx.compose.ui.input.pointer.pointerHoverIcon
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntRect
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Popup
import androidx.compose.ui.window.PopupPositionProvider
import androidx.compose.ui.window.PopupProperties
import com.aurea.aurea.ui.ds.MouseScrub
import com.aurea.aurea.ui.ds.PhysicalKeypad
import com.aurea.aurea.ui.theme.AureaColors
import kotlin.math.abs

/**
 * Números com o mouse, como no After Effects: arrastar o valor (ou o nome) ao
 * lado de uma régua muda o número; para a direita aumenta, Shift 10 vezes mais
 * rápido, Ctrl 10 vezes mais fino. Um clique abre o cartão de digitar.
 */
object PcScrub {
    private var mouse = Offset.Zero

    fun install() {
        MouseScrub.enabled = true
        PhysicalKeypad.card = { outside, content -> Card(outside, content) }
    }

    /** A régua da linha em que o ponteiro está, quando ele está fora dela. */
    private fun rulerBeside(host: Any?, at: Offset, reach: Float): MouseScrub.Ruler? {
        var best: MouseScrub.Ruler? = null
        var distance = reach
        for (r in MouseScrub.rulers) {
            val b = r.bounds
            if (r.host != host || b.isEmpty || at.y < b.top || at.y > b.bottom) continue
            val d = if (at.x < b.left) b.left - at.x else at.x - b.right
            if (d <= 0f) return null
            if (d < distance) { distance = d; best = r }
        }
        return best
    }

    fun Modifier.scrubsNumbers(host: Any? = null): Modifier = composed {
        var resize by remember { mutableStateOf(false) }
        pointerHoverIcon(if (resize) east else PointerIcon.Default, overrideDescendants = resize).pointerInput(Unit) {
            awaitPointerEventScope {
                var ruler: MouseScrub.Ruler? = null
                var down = Offset.Zero
                var value = 0f
                var dragging = false
                try {
                    while (true) {
                        val e = awaitPointerEvent(PointerEventPass.Initial)
                        val c = e.changes.firstOrNull() ?: continue
                        mouse = c.position
                        if (e.type == PointerEventType.Press && e.buttons.isPrimaryPressed && !dragging) { ruler = rulerBeside(host, c.position, 100f * density); down = c.position }
                        val r = ruler
                        if (!c.pressed) {
                            if (dragging) { dragging = false; c.consume(); r?.end?.invoke() }
                            ruler = null
                            resize = e.type != PointerEventType.Exit && rulerBeside(host, c.position, 100f * density) != null
                            continue
                        }
                        if (r == null || e.type != PointerEventType.Move) continue
                        if (!dragging) {
                            if (abs(c.position.x - down.x) < 4f || abs(c.position.y - down.y) > abs(c.position.x - down.x)) continue
                            dragging = true
                            value = r.start().takeIf { it.isFinite() } ?: 0f
                            r.begin()
                        }
                        val gain = if (PcKeys.shift) 10f else if (PcKeys.ctrl) 0.1f else 1f
                        val lo = (if (r.min.isNaN()) Float.NEGATIVE_INFINITY else r.min).coerceAtMost(value)
                        val hi = (if (r.max.isNaN()) Float.POSITIVE_INFINITY else r.max).coerceAtLeast(value)
                        value = (value + (c.position.x - c.previousPosition.x) / density * r.unitsPerDp() * gain).coerceIn(lo, hi)
                        r.send(value)
                        c.consume()
                    }
                } finally { if (dragging) ruler?.end?.invoke() }
            }
        }
    }

    private val east = PointerIcon(java.awt.Cursor(java.awt.Cursor.E_RESIZE_CURSOR))

    @Composable
    private fun Card(outside: () -> Unit, content: @Composable () -> Unit) {
        val at = remember { mouse }
        Popup(object : PopupPositionProvider {
            override fun calculatePosition(anchorBounds: IntRect, windowSize: IntSize, layoutDirection: LayoutDirection, popupContentSize: IntSize) = IntOffset(
                (at.x.toInt() - popupContentSize.width / 2).coerceIn(8, (windowSize.width - popupContentSize.width - 8).coerceAtLeast(8)),
                (at.y.toInt() + 24).let { if (it + popupContentSize.height + 8 > windowSize.height) at.y.toInt() - popupContentSize.height - 24 else it }.coerceAtLeast(8),
            )
        }, onDismissRequest = outside, properties = PopupProperties(focusable = true)) {
            val shape = RoundedCornerShape(12.dp)
            Box(Modifier.width(270.dp).clip(shape).background(AureaColors.EditorPanel).border(1.dp, AureaColors.Hairline, shape)) { content() }
        }
    }
}
