package com.aurea.aurea.editor.panels

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// PEÇAS DOS PAINÉIS 3D (16/12/2026, refeitos a pedido do dono): cada opção é um
// CARTÃO com a foto dela (o motor calcula: scene3d/SceneMood.hpp) e cada efeito
// é um bloco com interruptor — os ajustes só aparecem quando ele está ligado.
// Par do iOS: Scene3DPanels.swift.
// =============================================================================

/** Tipos de cartão do motor (scene3d::SceneCard). */
internal const val SCENE_CARD_MOOD = 0
internal const val SCENE_CARD_LIGHT = 1
internal const val SCENE_CARD_FLOOR = 2
private const val SCENE_CARD_W = 192
private const val SCENE_CARD_H = 132

/** A foto do cartão (não depende do projeto: a pronta fica guardada). */
@Composable
internal fun rememberSceneCard(store: EditorStore, kind: Int, index: Int): ImageBitmap? {
    val key = "s:$kind:$index"
    var shown by remember(key) { mutableStateOf(MaterialThumbs.peek(key)) }
    LaunchedEffect(key) {
        if (shown == null) MaterialThumbs.load(key) { store.renderSceneCard(kind, index, SCENE_CARD_W, SCENE_CARD_H) }?.let { shown = it }
    }
    return shown
}

/** Um cartão: a foto (ou um ícone, quando não há foto) e o nome embaixo. O escolhido tem a borda acesa. */
@Composable
internal fun SceneCardTile(
    label: String, thumb: ImageBitmap?, on: Boolean, tag: String, modifier: Modifier = Modifier, glyph: Char? = null, onClick: () -> Unit,
) {
    val min = com.aurea.aurea.ui.ds.LocalAureaMin.current
    Column(
        modifier.testTag(tag)
            .semantics(mergeDescendants = true) { selected = on; role = Role.Button; contentDescription = label }
            .tocavel(shrink = 0.97f, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        // 18/12/2026 (painéis 3D refeitos): cantos 12, sem moldura em repouso; aceso = borda destaque.
        val am = com.aurea.aurea.ui.ds.LocalAmParams.current
        val corner = if (am && !min) 6.dp else 12.dp
        val shape = RoundedCornerShape(corner)
        Box(
            Modifier.fillMaxWidth().aspectRatio(SCENE_CARD_W.toFloat() / SCENE_CARD_H).clip(shape)
                .background(if (min) Color.Transparent else if (on) AureaColors.AccentDim else if (am) AureaColors.FxLowSurface else AureaColors.Chip)
                .border(if (on && !min) 1.5.dp else 0.dp, if (on && !min) AureaColors.Accent else Color.Transparent, shape),
            contentAlignment = Alignment.Center,
        ) {
            if (thumb != null) Image(thumb, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize().padding(if (on && !min) 3.dp else 0.dp).clip(RoundedCornerShape(if (on && !min) corner - 3.dp else corner)))
            else if (glyph != null) CupertinoIcon(glyph, if (min) 24.dp else 20.dp, if (min) com.aurea.aurea.ui.ds.minInk(on) else if (on) AureaColors.Accent else AureaColors.Muted)
        }
        Spacer(Modifier.height(5.dp))
        if (min) {
            Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center, style = com.aurea.aurea.ui.ds.minText(on, 11.5f))
            Spacer(Modifier.height(4.dp))
            com.aurea.aurea.ui.ds.MinDot(on)
        } else Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, fontWeight = if (on) FontWeight.W700 else FontWeight.W500,
                color = if (on) AureaColors.Accent else AureaColors.Text)))
    }
}

/** Cartões numa fileira que rola para o lado: sobra lugar para os ajustes logo abaixo. */
@Composable
internal fun SceneCardRow(content: @Composable RowScope.() -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAureaMin.current) { com.aurea.aurea.ui.ds.MinStrip(gap = 10.dp, content = content); return }
    Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = if (com.aurea.aurea.ui.ds.LocalAmParams.current) 4.dp else 8.dp, horizontal = 8.dp - kitSide(8.dp)),
        horizontalArrangement = Arrangement.spacedBy(8.dp), content = content)
}

/** Largura do cartão na fileira. */
internal val SceneCardWidth = 84.dp

/** Grade de [columns] colunas iguais. */
@Composable
internal fun <T> SceneCardGrid(items: List<T>, columns: Int = 3, tile: @Composable (T, Modifier) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(vertical = if (com.aurea.aurea.ui.ds.LocalAmParams.current) 4.dp else 8.dp, horizontal = 8.dp - kitSide(8.dp)), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        items.chunked(columns).forEach { line ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                line.forEach { tile(it, Modifier.weight(1f)) }
                repeat(columns - line.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

/** Um efeito da cena: nome, para que serve e o interruptor. Ligado, mostra os ajustes dele. */
@Composable
internal fun SceneSwitchBlock(
    title: String, hint: String, on: Boolean, tag: String, onSwitch: (Boolean) -> Unit, content: @Composable ColumnScope.() -> Unit,
) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) { AmCard(title, Modifier.testTag(tag), tag, on = on, onSwitch = onSwitch, content = content); return }
    Column(Modifier.fillMaxWidth().padding(vertical = 4.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.Chip).testTag(tag)) {
        Row(
            Modifier.fillMaxWidth().heightIn(min = 56.dp)
                .semantics(mergeDescendants = true) { contentDescription = title; role = Role.Switch; toggleableState = ToggleableState(on) }
                .tocavel(shrink = 1f) { onSwitch(!on) }.padding(horizontal = 12.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(Modifier.weight(1f)) {
                Text(title, style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W600,
                    color = if (on) AureaColors.Accent else AureaColors.Text)))
                Text(hint, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, lineHeight = 15.sp, color = AureaColors.Muted)))
            }
            Spacer(Modifier.width(10.dp))
            AureaToggle(checked = on, onCheckedChange = onSwitch)
        }
        if (on) Column(Modifier.fillMaxWidth().padding(start = 10.dp, end = 10.dp, bottom = 8.dp), content = content)
    }
}
