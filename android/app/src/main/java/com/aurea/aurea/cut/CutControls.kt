package com.aurea.aurea.cut

import androidx.annotation.StringRes
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · peças próprias dos painéis. Alvos de 44 dp, uma ação por linha.
// =============================================================================

/** A moldura de todo painel: título no meio, "tirar" à esquerda e ✓ à direita. */
@Composable
internal fun CutPanelFrame(
    title: String,
    tag: String,
    onDone: () -> Unit,
    modifier: Modifier = Modifier,
    leading: (@Composable () -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    Column(modifier.fillMaxSize().background(AureaColors.EditorPanel).testTag("cut.panel.$tag")) {
        Row(Modifier.fillMaxWidth().height(46.dp).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.width(96.dp), contentAlignment = Alignment.CenterStart) { leading?.invoke() }
            Text(title, style = AureaType.of(14.5f, FontWeight.W600), maxLines = 1, overflow = TextOverflow.Ellipsis,
                textAlign = TextAlign.Center, modifier = Modifier.weight(1f))
            Box(Modifier.width(96.dp), contentAlignment = Alignment.CenterEnd) {
                CutIconButton(CutIcon.Check, stringResource(R.string.ac_done), "cut.panel.done", tint = AureaColors.Accent, onClick = onDone)
            }
        }
        content()
    }
}

/** O corpo que rola dos painéis de controles. */
@Composable
internal fun ColumnScope.CutPanelBody(content: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 16.dp).padding(bottom = 16.dp), content = content)
}

@Composable
internal fun CutIconButton(
    icon: CutIcon, label: String, tag: String, modifier: Modifier = Modifier, tint: Color = AureaColors.Text,
    enabled: Boolean = true, size: Dp = 44.dp, glyph: Dp = 22.dp, onClick: () -> Unit,
) {
    Box(modifier.size(size).semantics { contentDescription = label }.testTag(tag).tocavel(enabled = enabled, onClick = onClick), contentAlignment = Alignment.Center) {
        CutGlyph(icon, if (enabled) tint else AureaColors.Disabled, glyph)
    }
}

/** "Tirar" / "Restaurar" no canto do painel. */
@Composable
internal fun CutHeadAction(label: String, tag: String, enabled: Boolean = true, onClick: () -> Unit) {
    Box(Modifier.heightIn(min = 44.dp).testTag(tag).tocavel(enabled = enabled, onClick = onClick).padding(horizontal = 10.dp), contentAlignment = Alignment.Center) {
        Text(label, style = AureaType.of(13f, FontWeight.W500, color = if (enabled) AureaColors.Muted else AureaColors.Disabled), maxLines = 1)
    }
}

/**
 * A linha de valor do AUREACUT: nome em cima, barra cheia a partir de [origin],
 * número que abre o teclado e, quando a propriedade anima, o losango.
 * Um arrasto = um passo de desfazer ([onStart] / [onEnd]).
 */
@Composable
internal fun CutSlider(
    label: String, value: Float, range: ClosedFloatingPointRange<Float>, tag: String,
    modifier: Modifier = Modifier, origin: Float = range.start, default: Float? = null, enabled: Boolean = true,
    typed: ClosedFloatingPointRange<Float> = range,
    format: (Float) -> String = { it.roundToInt().toString() },
    key: Boolean? = null, onKey: (() -> Unit)? = null,
    onStart: () -> Unit = {}, onEnd: () -> Unit = {}, onChange: (Float) -> Unit,
) {
    val haptic = LocalHapticFeedback.current
    var dragging by remember { mutableStateOf(false) }
    var live by remember { mutableFloatStateOf(value) }
    var typing by rememberSaveable { mutableStateOf(false) }
    val shown = if (dragging) live else value
    val change by rememberUpdatedState(onChange)
    val start by rememberUpdatedState(onStart)
    val end by rememberUpdatedState(onEnd)
    val current by rememberUpdatedState(value)
    val span = (range.endInclusive - range.start).takeIf { it > 0f && it.isFinite() } ?: 1f
    val rest = default ?: origin
    Column(modifier.fillMaxWidth().padding(vertical = 4.dp)) {
        Row(Modifier.fillMaxWidth().heightIn(min = 26.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(label, style = AureaType.of(12.5f, color = if (enabled) AureaColors.Muted else AureaColors.Disabled), maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
            if (onKey != null) CutIconButton(if (key == true) CutIcon.KeyFull else CutIcon.Key, stringResource(if (key == true) R.string.ac_key_remove else R.string.ac_key_add),
                "$tag.key", tint = if (key == true) AureaColors.Keyframe else AureaColors.Subtle, enabled = enabled, size = 34.dp, glyph = 16.dp, onClick = onKey)
            Box(Modifier.clip(RoundedCornerShape(7.dp)).background(AureaColors.Chip).tocavel(enabled = enabled) { typing = true }.padding(horizontal = 9.dp, vertical = 4.dp).testTag("$tag.value")) {
                Text(format(shown), style = AureaType.of(12.5f, FontWeight.W600, color = if (enabled) AureaColors.Text else AureaColors.Disabled).copy(fontFeatureSettings = "tnum"), maxLines = 1)
            }
        }
        Canvas(
            Modifier.fillMaxWidth().height(34.dp).testTag(tag)
                .semantics {
                    contentDescription = label
                    stateDescription = format(shown)
                    progressBarRangeInfo = ProgressBarRangeInfo(shown.coerceIn(range), range)
                    if (enabled) setProgress { target -> start(); change(target.coerceIn(range)); end(); true }
                }
                .pointerInput(enabled, range.start, range.endInclusive) {
                    if (!enabled) return@pointerInput
                    val pad = 10.dp.toPx()
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        val width = (size.width - pad * 2).coerceAtLeast(1f)
                        var moved = false
                        var x = down.position.x
                        val base = current
                        val from = down.position.x
                        // O arrasto é relativo: encostar o dedo não pula o valor.
                        while (true) {
                            val event = awaitPointerEvent()
                            val p = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!p.pressed) {
                                if (!moved && !p.isConsumed) {
                                    val next = (range.start + ((p.position.x - pad) / width) * span).coerceIn(range)
                                    start(); change(next); end()
                                }
                                break
                            }
                            val d = p.positionChange()
                            if (!moved) {
                                val dx = abs(p.position.x - from); val dy = abs(p.position.y - down.position.y)
                                if (dy > viewConfiguration.touchSlop && dy > dx) break
                                if (dx < viewConfiguration.touchSlop) continue
                                moved = true; dragging = true; live = base; x = p.position.x; start()
                            }
                            x += d.x
                            p.consume()
                            var next = (base + ((p.position.x - from) / width) * span).coerceIn(range)
                            if (abs(next - rest) < span * .012f) { if (live != rest) haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove); next = rest }
                            if (next != live) { live = next; change(next) }
                        }
                        if (moved) { dragging = false; end() }
                    }
                },
        ) {
            val pad = 10.dp.toPx()
            val y = size.height / 2f
            val h = 4.dp.toPx()
            val w = size.width - pad * 2
            fun at(v: Float) = pad + ((v - range.start) / span).coerceIn(0f, 1f) * w
            drawRoundRect(AureaColors.ChipHigh, Offset(pad, y - h / 2), Size(w, h), CornerRadius(h / 2))
            val a = at(origin); val b = at(shown)
            val fill = if (enabled) AureaColors.Accent else AureaColors.Disabled
            drawRoundRect(fill, Offset(min(a, b), y - h / 2), Size(abs(b - a), h), CornerRadius(h / 2))
            if (rest > range.start && rest < range.endInclusive) drawCircle(AureaColors.Subtle, 2.dp.toPx(), Offset(at(rest), y + 9.dp.toPx()))
            drawCircle(if (enabled) Color.White else AureaColors.Disabled, (if (dragging) 10 else 8).dp.toPx(), Offset(b, y))
        }
    }
    if (typing) CutNumberDialog(label, format(value).filter { it.isDigit() || it == '-' || it == '.' || it == ',' }, onDismiss = { typing = false }) { number ->
        typing = false
        start(); change(number.coerceIn(typed)); end()
    }
}

@Composable
internal fun CutNumberDialog(title: String, initial: String, onDismiss: () -> Unit, onValue: (Float) -> Unit) {
    var text by rememberSaveable { mutableStateOf(initial) }
    val focus = remember { FocusRequester() }
    fun done() { text.replace(',', '.').toFloatOrNull()?.takeIf { it.isFinite() }?.let(onValue) ?: onDismiss() }
    CutDialog(title, onDismiss, onConfirm = ::done) {
        BasicTextField(text, { text = it.filter { c -> c.isDigit() || c == '-' || c == '.' || c == ',' }.take(9) }, singleLine = true,
            textStyle = AureaType.of(22f, FontWeight.W600).copy(textAlign = TextAlign.Center), cursorBrush = SolidColor(AureaColors.Accent),
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal, imeAction = ImeAction.Done), keyboardActions = KeyboardActions(onDone = { done() }),
            modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip).padding(vertical = 14.dp).focusRequester(focus).testTag("cut.number"))
    }
    LaunchedEffect(Unit) { runCatching { focus.requestFocus() } }
}

@Composable
internal fun CutDialog(title: String, onDismiss: () -> Unit, onConfirm: (() -> Unit)? = null, @StringRes confirm: Int = R.string.ac_done, content: @Composable ColumnScope.() -> Unit) {
    androidx.compose.ui.window.Dialog(onDismissRequest = onDismiss) {
        Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(22.dp)).background(AureaColors.EditorPanelHigh).padding(18.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
            Text(title, style = AureaType.of(16f, FontWeight.W600))
            content()
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                CutButton(stringResource(R.string.ac_cancel), "cut.dialog.cancel", Modifier.weight(1f), strong = false, onClick = onDismiss)
                if (onConfirm != null) CutButton(stringResource(confirm), "cut.dialog.ok", Modifier.weight(1f), onClick = onConfirm)
            }
        }
    }
}

@Composable
internal fun CutButton(label: String, tag: String, modifier: Modifier = Modifier, strong: Boolean = true, enabled: Boolean = true, icon: CutIcon? = null, onClick: () -> Unit) {
    val ink = when { !enabled -> AureaColors.Disabled; strong -> AureaColors.OnAccent; else -> AureaColors.Text }
    Row(modifier.heightIn(min = 44.dp).clip(RoundedCornerShape(12.dp)).background(if (strong && enabled) AureaColors.Accent else AureaColors.Chip)
        .testTag(tag).tocavel(enabled = enabled, onClick = onClick).padding(horizontal = 14.dp, vertical = 10.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally), verticalAlignment = Alignment.CenterVertically) {
        if (icon != null) CutGlyph(icon, ink, 18.dp)
        Text(label, style = AureaType.of(14f, FontWeight.W600, color = ink), maxLines = 2, textAlign = TextAlign.Center)
    }
}

/** Abas do painel: texto com um traço embaixo da ativa. */
@Composable
internal fun CutTabs(labels: List<String>, selected: Int, tag: String, modifier: Modifier = Modifier, onSelect: (Int) -> Unit) {
    Row(modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 8.dp)) {
        labels.forEachIndexed { i, label ->
            val on = i == selected
            Column(Modifier.heightIn(min = 40.dp).testTag("$tag.$i").semantics { this.selected = on; role = Role.Tab }.tocavel(role = Role.Tab) { onSelect(i) }.padding(horizontal = 12.dp),
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                Text(label, style = AureaType.of(13.5f, if (on) FontWeight.W600 else FontWeight.W400, color = if (on) AureaColors.Text else AureaColors.Muted), maxLines = 1)
                Spacer(Modifier.height(5.dp))
                Box(Modifier.width(18.dp).height(2.dp).clip(CircleShape).background(if (on) AureaColors.Accent else Color.Transparent))
            }
        }
    }
}

/** Escolha curta: uma pílula por opção, em faixa que rola. */
@Composable
internal fun CutChips(labels: List<String>, selected: Int, tag: String, modifier: Modifier = Modifier, onSelect: (Int) -> Unit) {
    Row(modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 6.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        labels.forEachIndexed { i, label ->
            val on = i == selected
            Box(Modifier.heightIn(min = 36.dp).clip(RoundedCornerShape(10.dp)).background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                .border(1.dp, if (on) AureaColors.Accent else Color.Transparent, RoundedCornerShape(10.dp))
                .testTag("$tag.$i").semantics { this.selected = on }.tocavel(role = Role.RadioButton) { onSelect(i) }.padding(horizontal = 13.dp, vertical = 8.dp), contentAlignment = Alignment.Center) {
                Text(label, style = AureaType.of(13f, if (on) FontWeight.W600 else FontWeight.W400, color = if (on) AureaColors.Accent else AureaColors.Text), maxLines = 1)
            }
        }
    }
}

@Composable
internal fun CutSwitchRow(label: String, on: Boolean, tag: String, detail: String? = null, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    val knob by animateFloatAsState(if (on) 1f else 0f, label = "cutSwitch")
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag(tag).semantics(mergeDescendants = true) { toggleableState = if (on) ToggleableState.On else ToggleableState.Off }
        .tocavel(enabled = enabled, role = Role.Switch, shrink = 1f) { onChange(!on) }.padding(vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(end = 12.dp)) {
            Text(label, style = AureaType.of(14f, color = if (enabled) AureaColors.Text else AureaColors.Disabled))
            if (detail != null) Text(detail, style = AureaType.of(12f, color = AureaColors.Muted, lineHeight = 1.3f))
        }
        Box(Modifier.size(44.dp, 26.dp).clip(CircleShape).background(if (on && enabled) AureaColors.Accent else AureaColors.ChipHigh)) {
            Box(Modifier.offset { IntOffset((3.dp.toPx() + knob * 18.dp.toPx()).roundToInt(), 3.dp.roundToPx()) }.size(20.dp).clip(CircleShape).background(if (on && enabled) AureaColors.OnAccent else Color.White))
        }
    }
}

/** Uma linha que faz alguma coisa. */
@Composable
internal fun CutActionRow(icon: CutIcon, label: String, tag: String, enabled: Boolean = true, trailing: (@Composable () -> Unit)? = null, onClick: () -> Unit) {
    Row(Modifier.fillMaxWidth().heightIn(min = 48.dp).testTag(tag).tocavel(enabled = enabled, shrink = 1f, onClick = onClick).padding(vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        CutGlyph(icon, if (enabled) AureaColors.Text else AureaColors.Disabled, 20.dp)
        Text(label, style = AureaType.of(14f, color = if (enabled) AureaColors.Text else AureaColors.Disabled), modifier = Modifier.weight(1f))
        trailing?.invoke()
    }
}

@Composable
internal fun CutNote(text: String, modifier: Modifier = Modifier, danger: Boolean = false) =
    Text(text, style = AureaType.of(12.5f, color = if (danger) AureaColors.Danger else AureaColors.Muted, lineHeight = 1.35f), modifier = modifier.fillMaxWidth().padding(vertical = 8.dp))

@Composable
internal fun CutSection(text: String) =
    Text(text, style = AureaType.of(12.5f, FontWeight.W600, color = AureaColors.Subtle), modifier = Modifier.padding(top = 14.dp, bottom = 4.dp))

// --- Cor ---------------------------------------------------------------------------

private val swatches = longArrayOf(0xFFFFFFFF, 0xFF000000, 0xFF8E8E93, 0xFFFF3B30, 0xFFFF9500, 0xFFFFCC00, 0xFF34C759, 0xFF00C7BE, 0xFF32ADE6, 0xFF007AFF, 0xFF5856D6, 0xFFAF52DE, 0xFFFF2D55, 0xFFA2845E, 0xFFFFD6E0, 0xFFCDE7FF)

/** Cor: amostras prontas e o "+", que abre o seletor completo. Valores sRGB 0..1. */
@Composable
internal fun CutColorRow(label: String, color: FloatArray, tag: String, allowNone: Boolean = false, onChange: (FloatArray) -> Unit) {
    var picking by rememberSaveable { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
        Text(label, style = AureaType.of(12.5f, color = AureaColors.Muted), modifier = Modifier.padding(bottom = 6.dp))
        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(9.dp), verticalAlignment = Alignment.CenterVertically) {
            if (allowNone) CutSwatch(null, color.getOrElse(3) { 1f } <= 0f, stringResource(R.string.ac_none), "$tag.none") { onChange(floatArrayOf(color[0], color[1], color[2], 0f)) }
            val opened = stringResource(R.string.ac_color_custom)
            Box(Modifier.size(34.dp).clip(CircleShape).background(Brush.sweepGradient(rainbow)).semantics { contentDescription = opened }.testTag("$tag.custom").tocavel { picking = true }, contentAlignment = Alignment.Center) {
                Box(Modifier.size(20.dp).clip(CircleShape).background(cutColor(color)), contentAlignment = Alignment.Center) { CutGlyph(CutIcon.Plus, if (luma(color) > .6f) Color.Black else Color.White, 13.dp) }
            }
            swatches.forEach { argb ->
                val c = Color(argb)
                val rgba = floatArrayOf(c.red, c.green, c.blue, 1f)
                val on = color.getOrElse(3) { 1f } > 0f && (0..2).all { abs(rgba[it] - color[it]) < .004f }
                CutSwatch(c, on, "#%06X".format(argb and 0xFFFFFF), "$tag.${argb.toString(16)}") { onChange(rgba) }
            }
        }
    }
    if (picking) CutColorDialog(label, color, { picking = false }, onChange)
}

@Composable
private fun CutSwatch(color: Color?, on: Boolean, label: String, tag: String, onClick: () -> Unit) {
    Box(Modifier.size(34.dp).semantics { contentDescription = label; selected = on }.testTag(tag).tocavel(onClick = onClick).border(2.dp, if (on) AureaColors.Accent else Color.Transparent, CircleShape).padding(4.dp)
        .clip(CircleShape).background(color ?: AureaColors.Chip).border(1.dp, AureaColors.Hairline, CircleShape), contentAlignment = Alignment.Center) {
        if (color == null) CutGlyph(CutIcon.Close, AureaColors.Muted, 14.dp)
    }
}

internal fun cutColor(v: FloatArray) = Color(v[0].coerceIn(0f, 1f), v[1].coerceIn(0f, 1f), v[2].coerceIn(0f, 1f), v.getOrElse(3) { 1f }.coerceIn(0f, 1f))
private fun luma(v: FloatArray) = v[0] * .3f + v[1] * .59f + v[2] * .11f
private val rainbow = listOf(Color.Red, Color.Yellow, Color.Green, Color.Cyan, Color.Blue, Color.Magenta, Color.Red)

@Composable
private fun CutColorDialog(title: String, color: FloatArray, onDismiss: () -> Unit, onChange: (FloatArray) -> Unit) {
    val hsv = remember { FloatArray(3).also { android.graphics.Color.colorToHSV(android.graphics.Color.rgb((color[0] * 255).roundToInt(), (color[1] * 255).roundToInt(), (color[2] * 255).roundToInt()), it) } }
    var h by remember { mutableFloatStateOf(hsv[0]) }
    var s by remember { mutableFloatStateOf(hsv[1]) }
    var v by remember { mutableFloatStateOf(hsv[2]) }
    val now = Color.hsv(h.coerceIn(0f, 360f), s, v)
    var hex by remember { mutableStateOf("") }
    fun hexOf(c: Color) = "%02X%02X%02X".format((c.red * 255).roundToInt(), (c.green * 255).roundToInt(), (c.blue * 255).roundToInt())
    LaunchedEffect(h, s, v) { hex = hexOf(now) }
    CutDialog(title, onDismiss, onConfirm = { onChange(floatArrayOf(now.red, now.green, now.blue, 1f)); onDismiss() }) {
        Canvas(Modifier.fillMaxWidth().height(170.dp).clip(RoundedCornerShape(12.dp)).pointerInput(Unit) {
            awaitEachGesture {
                val down = awaitFirstDown()
                fun take(p: Offset) { s = (p.x / size.width).coerceIn(0f, 1f); v = 1f - (p.y / size.height).coerceIn(0f, 1f) }
                take(down.position)
                while (true) { val e = awaitPointerEvent().changes.firstOrNull { it.pressed } ?: break; e.consume(); take(e.position) }
            }
        }) {
            drawRect(Brush.horizontalGradient(listOf(Color.White, Color.hsv(h.coerceIn(0f, 360f), 1f, 1f))))
            drawRect(Brush.verticalGradient(listOf(Color.Transparent, Color.Black)))
            drawCircle(Color.White, 9.dp.toPx(), Offset(s * size.width, (1f - v) * size.height), style = Stroke(2.5f.dp.toPx()))
        }
        Canvas(Modifier.fillMaxWidth().height(28.dp).clip(CircleShape).pointerInput(Unit) {
            awaitEachGesture {
                val down = awaitFirstDown()
                h = (down.position.x / size.width).coerceIn(0f, 1f) * 360f
                while (true) { val e = awaitPointerEvent().changes.firstOrNull { it.pressed } ?: break; e.consume(); h = (e.position.x / size.width).coerceIn(0f, 1f) * 360f }
            }
        }) {
            drawRect(Brush.horizontalGradient(rainbow))
            drawCircle(Color.White, 11.dp.toPx(), Offset((h / 360f * size.width).coerceIn(12.dp.toPx(), max(12.dp.toPx(), size.width - 12.dp.toPx())), size.height / 2), style = Stroke(3.dp.toPx()))
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Box(Modifier.size(44.dp).clip(RoundedCornerShape(10.dp)).background(now))
            Text("#", style = AureaType.of(16f, color = AureaColors.Muted))
            BasicTextField(hex, { typed ->
                hex = typed.uppercase().filter { it in "0123456789ABCDEF" }.take(6)
                if (hex.length == 6) {
                    val c = hex.toInt(16)
                    val out = FloatArray(3); android.graphics.Color.colorToHSV(c or (0xFF shl 24), out)
                    h = out[0]; s = out[1]; v = out[2]
                }
            }, singleLine = true, textStyle = AureaType.of(17f, FontWeight.W600), cursorBrush = SolidColor(AureaColors.Accent),
                modifier = Modifier.weight(1f).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).padding(12.dp).testTag("cut.color.hex"))
        }
    }
}

/** O quadro vazio de uma lista. */
@Composable
internal fun CutEmpty(text: String, modifier: Modifier = Modifier) {
    Box(modifier.fillMaxWidth().padding(24.dp), contentAlignment = Alignment.Center) {
        Text(text, style = AureaType.of(13.5f, color = AureaColors.Muted, lineHeight = 1.4f), textAlign = TextAlign.Center)
    }
}

/** Um cartão de catálogo: miniatura quadrada e o nome embaixo. */
@Composable
internal fun CutTile(label: String, on: Boolean, tag: String, modifier: Modifier = Modifier, badge: (@Composable () -> Unit)? = null, onClick: () -> Unit, picture: @Composable () -> Unit) {
    Column(modifier.testTag(tag).semantics(mergeDescendants = true) { selected = on }.tocavel(onClick = onClick), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.fillMaxWidth().height(66.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).border(if (on) 2.dp else 0.dp, if (on) AureaColors.Accent else Color.Transparent, RoundedCornerShape(10.dp)), contentAlignment = Alignment.Center) {
            picture()
            if (badge != null) Box(Modifier.fillMaxSize().padding(4.dp), contentAlignment = Alignment.TopEnd) { badge() }
        }
        Text(label, style = AureaType.of(11f, color = if (on) AureaColors.Accent else AureaColors.Muted, lineHeight = 1.2f), maxLines = 2, overflow = TextOverflow.Ellipsis,
            textAlign = TextAlign.Center, modifier = Modifier.padding(top = 4.dp, bottom = 6.dp).fillMaxWidth())
    }
}

/** Preenche a altura que sobra (listas dentro do painel). */
internal fun Modifier.cutFill() = this.fillMaxWidth().fillMaxHeight()

/** Um item que se escolhe numa lista (fonte, idioma, álbum). */
internal fun Modifier.cutChoice(on: Boolean, onClick: () -> Unit) = this.semantics { selected = on }.tocavel(role = Role.RadioButton, shrink = 1f, onClick = onClick)
