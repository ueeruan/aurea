package com.aurea.aurea.editor.panels

import com.aurea.aurea.ui.ds.MinItem
import com.aurea.aurea.ui.ds.MinStrip
import com.aurea.aurea.ui.ds.MinFold
import com.aurea.aurea.ui.ds.LocalAureaMin
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// SELETOR DE MATERIAL (18/12/2026, rascunho do dono: "materials [ campo ]" ligado
// a um cartão com a lista, a escolhida marcada). Substitui a fileira de fichas
// "Tudo · Frente · Trás · Direita…" que saía cortada da tela: uma linha só com o
// material escolhido; tocar abre o cartão logo abaixo, ligado à linha, com todos
// os materiais (bola + nome). A escolhida tem a borda tracejada e o ✓. Escolher
// fecha o cartão. Par do iOS: `MaterialPickerView` (MaterialPickerView.swift).
// =============================================================================

/** Uma opção do seletor: [id] −1 = o objeto inteiro. */
internal class MaterialOption(
    val id: Int,
    val label: String,
    val thumb: ImageBitmap?,
    val fallback: Color,
    val tag: String,
)

@Composable
internal fun MaterialPicker(
    title: String,
    options: List<MaterialOption>,
    selected: Int,
    tag: String,
    onPick: (Int) -> Unit,
) {
    if (options.isEmpty()) return
    var open by rememberSaveable(tag) { mutableStateOf(false) }
    val current = options.firstOrNull { it.id == selected } ?: options.first()
    val turn by animateFloatAsState(if (open) 180f else 0f, tween(180), label = "chevron")
    val hint = stringResource(R.string.mat3d_picker_hint)
    if (LocalAureaMin.current) {
        // As partes em bolas numa fileira: um toque escolhe quem recebe.
        MinFold(stringResource(R.string.m3d_apply_to), current.label, tag, open, { open = it }) {
            MinStrip(Modifier.testTag("$tag.card")) {
                options.forEach { option ->
                    MinItem(option.label, option.id == current.id, Modifier.testTag(option.tag), width = androidx.compose.ui.unit.Dp.Unspecified, figure = 44.dp,
                        onClick = { if (option.id != current.id) onPick(option.id) }) { MaterialBall(option.thumb, option.fallback, 44.dp) }
                }
            }
        }
        return
    }
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        // Jeito do Alight Motion: rótulo na coluna dos nomes, caixa com a bola e o nome; a lista abre embaixo.
        Column(Modifier.fillMaxWidth()) {
            Row(Modifier.fillMaxWidth().heightIn(min = com.aurea.aurea.ui.ds.FxRow.List).padding(end = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                AmLabel(title)
                Row(
                    Modifier.weight(1f).height(38.dp).clip(RoundedCornerShape(6.dp)).background(AureaColors.FxLowSurface).testTag(tag)
                        .semantics(mergeDescendants = true) { role = Role.DropdownList; contentDescription = "$title: ${current.label}. $hint"; stateDescription = current.label }
                        .tocavel(shrink = 1f) { open = !open }.padding(horizontal = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    MaterialBall(current.thumb, current.fallback, 26.dp)
                    Spacer(Modifier.width(8.dp))
                    Text(current.label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f),
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)))
                    Box(Modifier.rotate(turn)) { CupertinoIcon(CupertinoGlyph.ChevronDown, 12.dp, AureaColors.FxListIcon) }
                }
            }
            if (open) Column(Modifier.fillMaxWidth().padding(horizontal = 6.dp, vertical = 2.dp).clip(RoundedCornerShape(5.dp))
                .background(AureaColors.FxLowSurface).heightIn(max = 264.dp).verticalScroll(rememberScrollState()).testTag("$tag.card")) {
                options.forEach { option ->
                    val on = option.id == current.id
                    Row(
                        Modifier.fillMaxWidth().heightIn(min = 44.dp).background(if (on) AureaColors.FxSegmentPick else Color.Transparent).testTag(option.tag)
                            .semantics(mergeDescendants = true) { this.selected = on; role = Role.RadioButton; contentDescription = option.label }
                            .tocavel(shrink = 1f) { open = false; if (!on) onPick(option.id) }.padding(horizontal = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        MaterialBall(option.thumb, option.fallback, 28.dp)
                        Text(option.label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(start = 10.dp),
                            style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, color = if (on) AureaColors.Accent else AureaColors.Text)))
                        if (on) CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 14.dp, AureaColors.Accent)
                    }
                }
            }
        }
        return
    }
    Column(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 4.dp)) {
        // A LINHA: "Material" à esquerda, a escolhida (bola + nome + ▾) à direita.
        Row(
            Modifier
                .fillMaxWidth()
                .heightIn(min = 52.dp)
                .clip(RoundedCornerShape(14.dp))
                .background(AureaColors.Chip)
                .border(1.dp, if (open) AureaColors.Accent.copy(alpha = 0.55f) else AureaColors.Border, RoundedCornerShape(14.dp))
                .testTag(tag)
                .semantics(mergeDescendants = true) {
                    role = Role.DropdownList
                    contentDescription = "$title: ${current.label}. $hint"
                    stateDescription = current.label
                }
                .tocavel(shrink = 0.99f) { open = !open }
                .padding(start = 14.dp, end = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(title, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W500, color = AureaColors.Muted)))
            Spacer(Modifier.weight(1f))
            MaterialBall(current.thumb, current.fallback, 28.dp)
            Spacer(Modifier.width(8.dp))
            Text(
                current.label,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f, fill = false),
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
            )
            Spacer(Modifier.width(6.dp))
            Box(Modifier.size(24.dp).rotate(turn), contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.ChevronDown, 13.dp, AureaColors.Muted)
            }
        }
        // O CARTÃO: preso à linha por um fio (o traço do rascunho), lista que rola com muitos materiais.
        AnimatedVisibility(
            visible = open,
            enter = expandVertically(tween(200), expandFrom = Alignment.Top) + fadeIn(tween(160)),
            exit = shrinkVertically(tween(140), shrinkTowards = Alignment.Top) + fadeOut(tween(100)),
        ) {
            Column(Modifier.fillMaxWidth()) {
                val line = AureaColors.Accent.copy(alpha = 0.55f)
                Canvas(Modifier.fillMaxWidth().height(10.dp)) {
                    val x = size.width - 34.dp.toPx()
                    drawLine(line, Offset(x, 0f), Offset(x, size.height), 1.5.dp.toPx())
                }
                Column(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(16.dp))
                        .background(AureaColors.SurfaceHigh)
                        .border(1.dp, AureaColors.Border, RoundedCornerShape(16.dp))
                        .heightIn(max = 300.dp)
                        .verticalScroll(rememberScrollState())
                        .padding(6.dp)
                        .testTag("$tag.card"),
                    verticalArrangement = Arrangement.spacedBy(2.dp),
                ) {
                    options.forEach { option ->
                        MaterialOptionRow(option, option.id == current.id) {
                            open = false
                            if (option.id != current.id) onPick(option.id)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun MaterialOptionRow(option: MaterialOption, on: Boolean, onClick: () -> Unit) {
    val accent = AureaColors.Accent
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 48.dp)
            .clip(RoundedCornerShape(11.dp))
            .background(if (on) AureaColors.AccentDim else Color.Transparent)
            .then(if (on) Modifier.drawBehindDashed(accent) else Modifier)
            .testTag(option.tag)
            .semantics(mergeDescendants = true) { selected = on; role = Role.RadioButton; contentDescription = option.label }
            .tocavel(shrink = 0.99f, onClick = onClick)
            .padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        MaterialBall(option.thumb, option.fallback, 30.dp)
        Spacer(Modifier.width(12.dp))
        Text(
            option.label,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f),
            style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                color = if (on) accent else AureaColors.Text)),
        )
        if (on) CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 14.dp, accent)
    }
}

/** A borda tracejada da escolhida (o tracejado do rascunho). */
private fun Modifier.drawBehindDashed(color: Color): Modifier = this.drawBehind {
    val stroke = 1.2.dp.toPx()
    drawRoundRect(
        color = color,
        topLeft = Offset(stroke / 2, stroke / 2),
        size = Size(size.width - stroke, size.height - stroke),
        cornerRadius = CornerRadius(11.dp.toPx()),
        style = Stroke(stroke, pathEffect = PathEffect.dashPathEffect(floatArrayOf(5.dp.toPx(), 4.dp.toPx()))),
    )
}

/** Linha que abre outra tela (ícone, nome e ›), 52 dp — a "PBR", o "Ambiente 3D". */
@Composable
internal fun NavRow3D(glyph: Char, label: String, tag: String, detail: String? = null, onClick: () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) { AmNavRow(glyph, label, tag, detail, onClick = onClick); return }
    Row(
        Modifier
            .fillMaxWidth()
            .padding(vertical = 4.dp)
            .heightIn(min = 52.dp)
            .clip(RoundedCornerShape(14.dp))
            .background(AureaColors.Chip)
            .testTag(tag)
            .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = label }
            .tocavel(shrink = 0.99f, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(glyph, 18.dp, AureaColors.Accent)
        Spacer(Modifier.width(12.dp))
        Column(Modifier.weight(1f)) {
            Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)))
            if (detail != null) Text(detail, maxLines = 2, overflow = TextOverflow.Ellipsis,
                style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)))
        }
        CupertinoIcon(CupertinoGlyph.ChevronRight, 13.dp, AureaColors.Muted)
    }
}
