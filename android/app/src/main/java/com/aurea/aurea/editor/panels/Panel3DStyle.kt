package com.aurea.aurea.editor.panels

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.ds.AureaToggle
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.draw.rotate
import androidx.compose.foundation.layout.widthIn

// =============================================================================
// 18/12/2026 — O ESTILO DOS PAINÉIS 3D (pedido do dono: "é pra refazer tudo em
// cor, light, materials etc... TUDO", premium e minimalista, com o tema do Aurea).
//
// Vale só dentro do painel 3D (Element3DPanel provê [Panel3DStyle]); o resto do
// app (vetor, máscara, texto) continua com o desenho de sempre. Regras:
//   · abas num controle segmentado de 44 dp, uma linha só;
//   · títulos de seção pequenos, em maiúsculas, com respiro em cima;
//   · materiais numa grade de colunas iguais (o nome nunca quebra a grade);
//   · cada linha tem 48 dp ou mais de toque; o escolhido é destaque + borda;
//   · transições de 150–200 ms.
// Par do iOS: Scene3DPanels.swift (`Panel3DStyle`).
// =============================================================================

/** Ligado dentro do painel 3D: as peças comuns (FormaKit, cartões, bolas) usam o desenho 3D. */
internal val Panel3DStyle get() = com.aurea.aurea.ui.ds.LocalParamRowMinimal

/** Largura de cada ladrilho da grade de materiais (posta pela [LookGrid] no estilo 3D). */
internal val LocalLookTileWidth = compositionLocalOf<Dp?> { null }

private val SegmentShape = RoundedCornerShape(12.dp)
private val SegmentInner = RoundedCornerShape(9.dp)

/**
 * As abas do painel 3D: controle segmentado (fundo Chip, a aba acesa em destaque), todas
 * dividindo a largura. Até 4: ícone e nome lado a lado (44 dp). Mais que isso (Ambiente 3D):
 * ícone em cima e nome embaixo (54 dp), para nenhuma sair cortada.
 */
@Composable
internal fun Segmented3DTabs(tabs: List<PanelIconTab>, selected: Int, group: String, onSelect: (Int) -> Unit) {
    val stacked = tabs.size > 4
    Box(Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 6.dp).semantics { contentDescription = group }) {
        Row(
            Modifier.fillMaxWidth().height(if (stacked) 54.dp else 44.dp).clip(SegmentShape).background(AureaColors.Chip)
                .selectableGroup().padding(3.dp),
            horizontalArrangement = Arrangement.spacedBy(2.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            tabs.forEachIndexed { i, tab ->
                val on = i == selected
                val bg by animateColorAsState(if (on) AureaColors.AccentDim else Color.Transparent, tween(180), label = "seg")
                val tint = if (on) AureaColors.Accent else AureaColors.Muted
                val cell = Modifier.weight(1f).fillMaxHeight().clip(SegmentInner).background(bg)
                    .testTag(tab.tag)
                    .selectable(selected = on, role = Role.Tab) { onSelect(i) }
                val labelStyle = AureaType.Base.merge(TextStyle(fontSize = if (stacked) 10.5.sp else 13.sp,
                    lineHeight = if (stacked) 12.sp else 16.sp,
                    fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                    color = if (on) AureaColors.Accent else AureaColors.Text))
                if (stacked) Column(cell.padding(horizontal = 2.dp), horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(3.dp, Alignment.CenterVertically)) {
                    CupertinoIcon(tab.glyph, 16.dp, tint)
                    Text(tab.label, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center, style = labelStyle)
                } else Row(cell.padding(horizontal = 8.dp),
                    horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
                    verticalAlignment = Alignment.CenterVertically) {
                    CupertinoIcon(tab.glyph, 15.dp, tint)
                    Text(tab.label, maxLines = 1, overflow = TextOverflow.Ellipsis, style = labelStyle)
                }
            }
        }
    }
}

/** Título de seção do 3D: 11 sp, maiúsculas, espaçado. */
@Composable
internal fun Title3D(text: String) {
    Spacer(Modifier.height(18.dp))
    Text(text.uppercase(), maxLines = 1, overflow = TextOverflow.Ellipsis,
        style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, letterSpacing = 0.8.sp, fontWeight = FontWeight.W700, color = AureaColors.Muted)))
    Spacer(Modifier.height(8.dp))
}

/** Linha de cor do 3D: nome, o código da cor e a amostra redonda. */
@Composable
internal fun ColorLine3D(label: String, color: Color, onClick: () -> Unit) {
    val hex = remember(color) { "#%06X".format(color.toArgb() and 0xFFFFFF) }
    Row(
        Modifier.fillMaxWidth().heightIn(min = 48.dp)
            .semantics(mergeDescendants = true) { contentDescription = "$label, $hex"; role = Role.Button }
            .tocavel(shrink = 1f, onClick = onClick),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, modifier = Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W500)))
        ColorSwatch3D(color, Modifier, onClick)
    }
}

/** A amostra de cor do 3D: o código (#RRGGBB) e a bola de 28 dp; 48 dp de toque. */
@Composable
internal fun ColorSwatch3D(color: Color, modifier: Modifier, onClick: () -> Unit) {
    val hex = remember(color) { "#%06X".format(color.toArgb() and 0xFFFFFF) }
    Row(modifier.heightIn(min = 48.dp).tocavel(shrink = 0.96f, onClick = onClick), verticalAlignment = Alignment.CenterVertically) {
        Text(hex, style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, color = AureaColors.Muted, fontFeatureSettings = "tnum")))
        Spacer(Modifier.width(10.dp))
        Box(Modifier.size(28.dp).clip(CircleShape).background(color).border(1.dp, Color.White.copy(alpha = 0.22f), CircleShape))
    }
}

/** Chip de escolha do 3D: pílula de 34 dp, acesa = fundo destaque e borda. */
@Composable
internal fun Chip3D(label: String, on: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Box(
        modifier.heightIn(min = 48.dp)
            .semantics(mergeDescendants = true) { selected = on }
            .tocavel(shrink = 1f, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        val shape = RoundedCornerShape(17.dp)
        Box(
            Modifier.height(34.dp).clip(shape)
                .background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                .then(if (on) Modifier.border(1.dp, AureaColors.Accent.copy(alpha = 0.7f), shape) else Modifier)
                .padding(horizontal = 14.dp),
            contentAlignment = Alignment.Center,
        ) {
            Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp,
                fontWeight = if (on) FontWeight.W700 else FontWeight.W500, color = if (on) AureaColors.Accent else AureaColors.Text)))
        }
    }
}

/** Grade de materiais do 3D: colunas iguais (5 no celular), o ladrilho mede a coluna. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun LookGrid3D(content: @Composable () -> Unit) {
    BoxWithConstraints(Modifier.fillMaxWidth().padding(vertical = 4.dp, horizontal = if (com.aurea.aurea.ui.ds.LocalAmParams.current) 8.dp else 0.dp)) {
        val gap = 8.dp
        val columns = ((maxWidth + gap) / (54.dp + gap)).toInt().coerceIn(4, 8)
        // −1 dp: o arredondamento para pixel não pode empurrar o último ladrilho para a linha de baixo.
        val tile = (maxWidth - gap * (columns - 1)) / columns - 1.dp
        CompositionLocalProvider(LocalLookTileWidth provides tile) {
            FlowRow(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(gap),
                verticalArrangement = Arrangement.spacedBy(10.dp), maxItemsInEachRow = columns) { content() }
        }
    }
}

/** Ladrilho de material do 3D: quadrado arredondado com a bola e o nome embaixo (duas linhas no máximo). */
@Composable
internal fun LookTile3D(label: String, thumb: ImageBitmap?, fallback: Color, on: Boolean, modifier: Modifier, enabled: Boolean, onClick: () -> Unit) {
    val width = LocalLookTileWidth.current ?: 76.dp
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    val shape = RoundedCornerShape(if (am) 6.dp else 14.dp)
    Column(
        modifier.width(width)
            .semantics(mergeDescendants = true) { selected = on; role = Role.Button; contentDescription = label }
            .tocavel(enabled = enabled, shrink = 0.96f, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(
            Modifier.fillMaxWidth().aspectRatio(1f).clip(shape)
                .background(if (on) AureaColors.AccentDim else if (am) AureaColors.FxLowSurface else AureaColors.Chip)
                .border(if (on) 1.5.dp else 0.dp, if (on) AureaColors.Accent else Color.Transparent, shape),
            contentAlignment = Alignment.Center,
        ) { MaterialBall(thumb, fallback, width * 0.66f) }
        Spacer(Modifier.height(5.dp))
        Text(label, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, lineHeight = 13.sp,
                fontWeight = if (on) FontWeight.W700 else FontWeight.W500, color = if (on) AureaColors.Accent else AureaColors.Text)))
    }
}

/** Botão de ação do 3D: linha de 52 dp (ícone destaque + nome), no lugar do ladrilho alto. */
@Composable
internal fun ActionRow3D(glyph: Char, label: String, tag: String, locked: Boolean, modifier: Modifier, onClick: () -> Unit) {
    Row(
        modifier.heightIn(min = 52.dp).clip(RoundedCornerShape(14.dp)).background(AureaColors.Chip).testTag(tag)
            .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = label }
            .tocavel(shrink = 0.97f) { if (!locked) onClick() }
            .padding(horizontal = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(glyph, 18.dp, if (locked) AureaColors.Muted else AureaColors.Accent)
        Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600,
                color = if (locked) AureaColors.Muted else AureaColors.Text)))
    }
}

/**
 * Escolha curta dentro de uma linha (alinhamento, segmentos do chanfro): pílula Chip com
 * as opções lado a lado; a acesa em destaque. Par do iOS `Segment3D`.
 */
@Composable
internal fun Segment3D(options: List<String>, selected: Int, tag: String, modifier: Modifier = Modifier, onPick: (Int) -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        com.aurea.aurea.ui.ds.FxSegmented(options, selected, onPick, modifier.fillMaxWidth().padding(end = 6.dp), tag = tag)
        return
    }
    Row(
        modifier.height(40.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip)
            .selectableGroup().padding(3.dp).testTag(tag),
        horizontalArrangement = Arrangement.spacedBy(2.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        options.forEachIndexed { i, label ->
            val on = i == selected
            val bg by animateColorAsState(if (on) AureaColors.AccentDim else Color.Transparent, tween(180), label = "seg3d")
            Box(
                Modifier.widthIn(min = 40.dp).fillMaxHeight().clip(RoundedCornerShape(8.dp)).background(bg)
                    .testTag("$tag.$i")
                    .selectable(selected = on, role = Role.RadioButton) { onPick(i) }
                    .padding(horizontal = 10.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp,
                    fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                    color = if (on) AureaColors.Accent else AureaColors.Text)))
            }
        }
    }
}

/** Linha "rótulo à esquerda, escolha à direita" do 3D (48 dp). */
@Composable
internal fun ChoiceLine3D(label: String, content: @Composable () -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAureaMin.current) {
        com.aurea.aurea.ui.ds.MinLine(label, keySlot = false) { Box(Modifier.weight(1.4f), contentAlignment = Alignment.CenterEnd) { content() } }
        return
    }
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) {
        Row(Modifier.fillMaxWidth().heightIn(min = com.aurea.aurea.ui.ds.FxRow.List), verticalAlignment = Alignment.CenterVertically) {
            AmLabel(label)
            Box(Modifier.weight(1f)) { content() }
        }
        return
    }
    Row(Modifier.fillMaxWidth().heightIn(min = 52.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(label, modifier = Modifier.weight(1f).padding(end = 8.dp), maxLines = 2, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W500, color = AureaColors.Text)))
        content()
    }
}

/**
 * Cabeçalho de seção do 3D: título pequeno em maiúsculas, seta discreta e o interruptor;
 * sem a faixa de fundo. Tocar recolhe (o [EnvSection] guarda o estado).
 */
@Composable
internal fun Section3DHeader(title: String, open: Boolean, turn: Float, on: Boolean?, onSwitch: ((Boolean) -> Unit)?, onToggle: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().padding(top = 10.dp).heightIn(min = 44.dp)
            .semantics(mergeDescendants = true) { heading() }
            .tocavel(shrink = 1f, onClick = onToggle)
            .padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(title.uppercase(), modifier = Modifier.weight(1f), maxLines = 1, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, letterSpacing = 0.8.sp, fontWeight = FontWeight.W700,
                color = if (on == false) AureaColors.Muted.copy(alpha = 0.7f) else AureaColors.Muted)))
        if (on != null && onSwitch != null) {
            AureaToggle(checked = on, onCheckedChange = onSwitch, modifier = Modifier.semantics {
                contentDescription = title
                role = Role.Switch
                toggleableState = ToggleableState(on)
            })
        }
        // Desligada não abre: sem a seta (só o interruptor).
        if (on != false) {
            if (on != null) Spacer(Modifier.width(8.dp))
            Box(Modifier.rotate(turn)) { CupertinoIcon(CupertinoGlyph.ChevronRight, 11.dp, AureaColors.Muted) }
        }
    }
}
