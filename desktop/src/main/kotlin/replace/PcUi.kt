package com.aurea.aurea.home

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.hoverable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsHoveredAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoIcon

// Peças das telas só do computador (início, novo projeto e configurações): alvos
// do tamanho do mouse, destaque ao passar o ponteiro e o atalho escrito ao lado.

/** Clique de computador: fundo [hover] ao passar o ponteiro, sem encolher. */
internal fun Modifier.pcClick(radius: Dp = 8.dp, rest: Color = Color.Transparent, hover: Color = AureaColors.EditorRowPill, enabled: Boolean = true, role: Role = Role.Button, onClick: () -> Unit) = composed {
    val source = remember { MutableInteractionSource() }
    val over by source.collectIsHoveredAsState()
    clip(RoundedCornerShape(radius)).background(if (over && enabled) hover else rest).hoverable(source)
        .clickable(interactionSource = source, indication = null, enabled = enabled, role = role, onClick = onClick)
}

@Composable
internal fun PcText(text: String, size: Float = 13f, color: Color = AureaColors.Text, weight: FontWeight = FontWeight.Normal, modifier: Modifier = Modifier, maxLines: Int = 1) =
    Text(text, color = color, fontSize = size.sp, lineHeight = (size * 1.35f).sp, fontWeight = weight, maxLines = maxLines, overflow = TextOverflow.Ellipsis, modifier = modifier)

@Composable
internal fun PcButton(label: String, modifier: Modifier = Modifier, glyph: Char? = null, keys: String? = null, primary: Boolean = false, danger: Boolean = false, enabled: Boolean = true, height: Dp = 36.dp, onClick: () -> Unit) {
    val ink = when { !enabled -> AureaColors.Disabled; primary -> AureaColors.OnAccent; danger -> AureaColors.LightDanger; else -> AureaColors.Text }
    Row(modifier.height(height).pcClick(9.dp, if (primary && enabled) AureaColors.Accent else AureaColors.EditorRowPill,
        if (primary) AureaColors.Accent.copy(alpha = 0.86f) else AureaColors.SurfaceHigh, enabled, onClick = onClick).padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.Center) {
        if (glyph != null) { CupertinoIcon(glyph, 16.dp, ink); Spacer(Modifier.width(9.dp)) }
        PcText(label, 13f, ink, FontWeight.SemiBold)
        if (keys != null) { Spacer(Modifier.width(12.dp)); PcText(keys, 11f, ink.copy(alpha = 0.62f)) }
    }
}

/** Opções lado a lado; a escolhida fica acesa. */
@Composable
internal fun <T> PcSegments(options: List<Pair<T, String>>, current: T, modifier: Modifier = Modifier, onPick: (T) -> Unit) =
    Row(modifier.clip(RoundedCornerShape(9.dp)).background(AureaColors.EditorRowPill).padding(2.dp)) {
        options.forEach { (value, label) ->
            val on = value == current
            Box(Modifier.semantics { selected = on }.pcClick(7.dp, if (on) AureaColors.Accent else Color.Transparent, if (on) AureaColors.Accent else AureaColors.SurfaceHigh, role = Role.RadioButton) { onPick(value) }
                .heightIn(min = 32.dp).padding(horizontal = 14.dp), contentAlignment = Alignment.Center) {
                PcText(label, 12.5f, if (on) AureaColors.OnAccent else AureaColors.Muted, FontWeight.SemiBold)
            }
        }
    }

@Composable
internal fun PcField(value: String, onChange: (String) -> Unit, placeholder: String, modifier: Modifier = Modifier, glyph: Char? = null, focus: FocusRequester? = null) =
    Row(modifier.height(36.dp).clip(RoundedCornerShape(9.dp)).background(AureaColors.EditorRowPill).border(1.dp, AureaColors.Hairline, RoundedCornerShape(9.dp)).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically) {
        if (glyph != null) { CupertinoIcon(glyph, 14.dp, AureaColors.Muted); Spacer(Modifier.width(9.dp)) }
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
            if (value.isEmpty()) PcText(placeholder, 13f, AureaColors.Muted)
            BasicTextField(value, onChange, singleLine = true, textStyle = AureaType.of(13f, color = AureaColors.Text), cursorBrush = SolidColor(AureaColors.Accent),
                modifier = Modifier.fillMaxWidth().then(if (focus != null) Modifier.focusRequester(focus) else Modifier).semantics { contentDescription = placeholder })
        }
    }

/** Uma linha das configurações: o nome e a explicação à esquerda, o controle à direita. */
@Composable
internal fun PcRow(title: String, note: String? = null, control: @Composable RowScope.() -> Unit) = Column {
    Row(Modifier.fillMaxWidth().heightIn(min = 56.dp).padding(vertical = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).padding(end = 24.dp)) {
            PcText(title, 13.5f, weight = FontWeight.Medium, maxLines = 2)
            if (note != null) PcText(note, 12f, AureaColors.Muted, maxLines = 4, modifier = Modifier.padding(top = 2.dp))
        }
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp), content = control)
    }
    Box(Modifier.fillMaxWidth().height(1.dp).background(AureaColors.EditorBarLine))
}

@Composable
internal fun PcSection(title: String) = PcText(title, 12f, AureaColors.Muted, FontWeight.SemiBold, Modifier.padding(top = 22.dp, bottom = 4.dp))
