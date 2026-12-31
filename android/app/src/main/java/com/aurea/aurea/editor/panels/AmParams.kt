package com.aurea.aurea.editor.panels

import com.aurea.aurea.ui.ds.AureaMin
import com.aurea.aurea.ui.ds.MinDot
import com.aurea.aurea.ui.ds.MinLine
import com.aurea.aurea.ui.ds.MinDims
import com.aurea.aurea.ui.ds.LocalAureaMin
import com.aurea.aurea.ui.theme.AureaSkin
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.ds.FxDropdownBox
import com.aurea.aurea.ui.ds.FxParamLabel
import com.aurea.aurea.ui.ds.FxRow
import com.aurea.aurea.ui.ds.FxSegmented
import com.aurea.aurea.ui.ds.KeyframeLook
import com.aurea.aurea.ui.ds.LocalAmParams
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.roundToInt

// =============================================================================
// PARÂMETROS NO JEITO DO ALIGHT MOTION (19/12/2026, pedido do dono: "refazer a UI do 3D
// environment, 3D e etc… tudo do jeito que é nos parâmetros do AM"). A mesma gramática do
// painel de Efeitos, para o 3D e as Legendas:
//
//   · tudo mora em CARTÕES "▾ Nome" que recolhem; o que liga e desliga tem o interruptor
//     no próprio cabeçalho;
//   · linha = rótulo (74) · régua · valor (56), 52 dp; escolha, cor e interruptor têm o
//     rótulo na mesma coluna;
//   · o ◆ é um só, o do trilho da esquerda: marca a linha escolhida ([Model3DKeys]);
//   · as abas são a coluna de ícones da direita ([PanelFrame]).
//
// Ligado por [LocalAmParams] (só o fluxo novo; o Aurea PC e o visual antigo não mudam).
// Referência: docs/rea/AM_fluxo_edicao_5.0.273.md §14. Par do iOS: AmParams.swift.
// =============================================================================

/** Liga o jeito do Alight Motion para [content] (régua enxuta e o trilho do interruptor desligado visível no cartão). */
@Composable
internal fun AmParams(on: Boolean = true, content: @Composable () -> Unit) {
    if (!on) { content(); return }
    androidx.compose.runtime.CompositionLocalProvider(LocalAmParams provides true, com.aurea.aurea.ui.ds.LocalParamRowMinimal provides true,
        com.aurea.aurea.ui.ds.LocalToggleOffTrack provides AureaColors.FxLowSurface, content = content)
}

/** A linha escolhida sem keyframe: acende o rótulo e apaga o ◆ do trilho. */
internal fun focusAmRow(tag: String) {
    Model3DKeys.target = tag
    Model3DKeys.look = KeyframeLook.None
    Model3DKeys.toggle = null
}

/** Mantém o ◆ do trilho em dia com a linha; sem nenhuma escolhida, a primeira animável vem escolhida. */
@Composable
internal fun AmKeySync(tag: String, look: KeyframeLook, onToggle: () -> Unit) {
    // Lido na composição: a troca da linha escolhida volta a passar por aqui.
    val mine = Model3DKeys.target == null || Model3DKeys.target == tag
    SideEffect { if (mine && (Model3DKeys.target == null || Model3DKeys.target == tag)) Model3DKeys.claim(tag, look, onToggle) }
}

/**
 * O CARTÃO: cabeçalho de 44 ("▾ Nome", com o interruptor quando há [onSwitch]) e as linhas
 * embaixo, no mesmo fundo. Tocar no nome recolhe. Desligado fica fechado; ligar abre.
 */
/** Títulos que a aba aberta já diz (painel 3D sem caixas): o grupo com um deles vem sem cabeçalho. */
internal val LocalMinTabTitles = androidx.compose.runtime.compositionLocalOf<Set<String>> { emptySet() }

@Composable
internal fun AmCard(
    title: String,
    modifier: Modifier = Modifier,
    tag: String = "",
    startOpen: Boolean = true,
    on: Boolean? = null,
    onSwitch: ((Boolean) -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    var open by rememberSaveable(title, tag) { mutableStateOf(startOpen) }
    val shown = open && on != false
    val turn by animateFloatAsState(if (shown) 90f else 0f, tween(160), label = "am.card")
    val a11y = stringResource(if (shown) R.string.fxui_a11y_section_collapse else R.string.fxui_a11y_section_expand, title)
    if (LocalAureaMin.current) {
        // O grupo que repete o nome da aba não ganha título: a aba já diz o que é.
        if (on == null && title in LocalMinTabTitles.current) { Column(modifier.fillMaxWidth(), content = content); return }
        // Sem cartão: o nome do grupo em texto; o que liga e desliga traz a chave na mesma linha.
        Column(modifier.fillMaxWidth().padding(top = 4.dp)) {
            Row(Modifier.fillMaxWidth().heightIn(min = 44.dp).padding(start = MinDims.Side, end = MinDims.Side), verticalAlignment = Alignment.CenterVertically) {
                Row(
                    Modifier.weight(1f).heightIn(min = 44.dp).testTag(if (tag.isEmpty()) "am.card" else "$tag.header")
                        .semantics { contentDescription = a11y; role = Role.Button; heading() }
                        .tocavel(shrink = 1f) { if (on == false) { open = true; onSwitch?.invoke(true) } else open = !open },
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false),
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = androidx.compose.ui.text.font.FontWeight.W700,
                            color = if (on == false) AureaColors.Muted else AureaColors.Text)))
                    if (on != false) { Spacer(Modifier.width(7.dp)); CupertinoIcon(CupertinoGlyph.ChevronRight, 11.dp, AureaColors.Muted, Modifier.rotate(turn)) }
                }
                if (on != null && onSwitch != null) AureaToggle(on, { if (it) open = true; onSwitch(it) }, Modifier.testTag("$tag.switch").semantics {
                    contentDescription = title; role = Role.Switch; toggleableState = ToggleableState(on)
                })
            }
            if (shown) Column(Modifier.fillMaxWidth(), content = content)
        }
        return
    }
    Column(modifier.padding(top = FxRow.Gap).fillMaxWidth().clip(RoundedCornerShape(AureaSkin.radius(5.dp))).background(AureaColors.FxListSurface)) {
        Row(Modifier.fillMaxWidth().height(FxRow.List), verticalAlignment = Alignment.CenterVertically) {
            Row(
                Modifier.weight(1f).height(FxRow.List).testTag(if (tag.isEmpty()) "am.card" else "$tag.header")
                    .semantics { contentDescription = a11y; role = Role.Button; heading() }
                    // Desligado: o toque no nome liga (não há o que abrir).
                    .tocavel(shrink = 1f) { if (on == false) { open = true; onSwitch?.invoke(true) } else open = !open }
                    .padding(start = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                CupertinoIcon(CupertinoGlyph.ChevronRight, 16.dp, AureaColors.Text.copy(alpha = if (on == false) 0.35f else 0.9f), Modifier.rotate(turn))
                Text(title, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(start = 8.dp, end = 6.dp),
                    style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = if (on == false) AureaColors.FxTipText else AureaColors.Text)))
            }
            if (on != null && onSwitch != null) {
                AureaToggle(on, { if (it) open = true; onSwitch(it) }, Modifier.testTag("$tag.switch").semantics {
                    contentDescription = title
                    role = Role.Switch
                    toggleableState = ToggleableState(on)
                })
                Spacer(Modifier.width(8.dp))
            }
        }
        if (shown) Column(Modifier.fillMaxWidth().padding(bottom = 6.dp), content = content)
    }
}

/**
 * Um grupo do painel: cartão no fluxo novo; fora dele, o título de sempre e o conteúdo solto.
 */
@Composable
internal fun KitGroup(title: String, tag: String = "", startOpen: Boolean = true, content: @Composable ColumnScope.() -> Unit) {
    if (LocalAmParams.current) { AmCard(title, tag = tag, startOpen = startOpen, content = content); return }
    Column(Modifier.fillMaxWidth()) { KitTitle(title); content() }
}

/** Cartão só no fluxo novo; fora dele o conteúdo fica solto, sem título a mais. */
@Composable
internal fun AmGroup(title: String, tag: String = "", modifier: Modifier = Modifier, startOpen: Boolean = true, content: @Composable ColumnScope.() -> Unit) {
    if (LocalAmParams.current) AmCard(title, modifier, tag, startOpen, content = content) else Column(modifier.fillMaxWidth(), content = content)
}

/** Recuo dos textos soltos dentro de um cartão (a coluna do rótulo); nenhum fora do fluxo novo. */
@Composable
internal fun kitInset(): Dp = if (LocalAmParams.current) 11.dp else 0.dp

/** Explicação que o fluxo novo dispensa (o cartão já diz o que é); fora dele, a dica de sempre. */
@Composable
internal fun KitNote(text: String) { if (!LocalAmParams.current) KitHint(text) }

/** Recuo lateral do conteúdo: nenhum no fluxo novo (a moldura já dá a margem dos cartões); [classic] fora dele. */
@Composable
internal fun kitSide(classic: Dp): Dp = if (LocalAmParams.current) 0.dp else classic

/** O rótulo da coluna da esquerda das linhas sem régua (mesma largura do rótulo da régua). */
@Composable
internal fun AmLabel(label: String, selected: Boolean = false, keyframe: KeyframeLook = KeyframeLook.None, width: Dp = FxRow.Label, onClick: (() -> Unit)? = null) =
    FxParamLabel(label, FxRow.Small - 2.dp, Modifier.padding(horizontal = FxRow.Margin), width = width, active = selected, keyframe = keyframe, onClick = onClick)

/** Linha de interruptor: o nome ocupa a linha, a chave à direita. */
@Composable
internal fun AmToggleRow(label: String, on: Boolean, modifier: Modifier = Modifier, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    if (LocalAureaMin.current) {
        MinLine(label, modifier.semantics(mergeDescendants = true) { contentDescription = label; role = Role.Switch; toggleableState = ToggleableState(on) },
            enabled = enabled, selected = on, keySlot = false, onLabel = { onChange(!on) }) { AureaToggle(checked = on, onCheckedChange = onChange, enabled = enabled) }
        return
    }
    Row(
        modifier.fillMaxWidth().heightIn(min = FxRow.List)
            .semantics(mergeDescendants = true) { contentDescription = label; role = Role.Switch; toggleableState = ToggleableState(on) }
            .tocavel(enabled = enabled, shrink = 1f) { onChange(!on) }
            .padding(start = 11.dp, end = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, modifier = Modifier.weight(1f).padding(end = 8.dp), maxLines = 2, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = FxRow.LabelText, color = if (enabled) AureaColors.FxLabelInk else AureaColors.FxDisabledText)))
        AureaToggle(checked = on, onCheckedChange = onChange, enabled = enabled)
    }
}

/** Linha de cor: rótulo · "R G B" · amostra. Com [onKey] a cor também vai ao ◆ do trilho. */
@Composable
internal fun AmColorRow(
    label: String, color: Color, modifier: Modifier = Modifier, tag: String = "", keyframe: KeyframeLook = KeyframeLook.None,
    onKey: (() -> Unit)? = null, trailing: (@Composable () -> Unit)? = null, onClick: () -> Unit,
) {
    val row = "color.$tag.$label"
    if (onKey != null) AmKeySync(row, keyframe, onKey)
    val focus = { if (onKey != null) Model3DKeys.claim(row, keyframe, onKey) else focusAmRow(row) }
    if (LocalAureaMin.current) {
        MinLine(label, modifier, look = keyframe, onKey = onKey?.let { k -> { focus(); k() } }, keyTag = "$row.key", onLabel = { focus(); onClick() }) {
            if (trailing != null) trailing()
            AmSwatch(label, color) { focus(); onClick() }
        }
        return
    }
    Row(modifier.fillMaxWidth().heightIn(min = FxRow.List), verticalAlignment = Alignment.CenterVertically) {
        AmLabel(label, Model3DKeys.target == row, keyframe) { focus() }
        AmColorCode(color, Modifier.weight(1f))
        if (trailing != null) trailing()
        AmSwatch(label, color) { focus(); onClick() }
    }
}

/** "R G B" da cor, como na linha de cor dos Efeitos. */
@Composable
internal fun AmColorCode(color: Color, modifier: Modifier = Modifier) =
    Text("${(color.red * 255).roundToInt()} ${(color.green * 255).roundToInt()} ${(color.blue * 255).roundToInt()}",
        maxLines = 1, modifier = modifier.padding(horizontal = 8.dp),
        style = AureaType.Base.merge(TextStyle(fontSize = FxRow.SmallText, color = AureaColors.FxColorText, fontFeatureSettings = "tnum", textDirection = TextDirection.Ltr)))

/** A amostra de cor (26 de desenho, 48 × 44 de toque). */
@Composable
internal fun AmSwatch(label: String, color: Color, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Box(
        modifier.size(48.dp, FxRow.List).semantics { contentDescription = label; role = Role.Button }.tocavel(shrink = 1f, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) { Box(Modifier.size(26.dp).clip(CircleShape).background(color).border(1.dp, Color.White.copy(alpha = 0.22f), CircleShape)) }
}

/** Escolha de UMA opção: poucas e curtas viram botões; muitas, uma caixa que abre a lista. */
@Composable
internal fun AmChoiceRow(
    label: String, options: List<String>, selected: Int, tag: String, modifier: Modifier = Modifier,
    enabled: Boolean = true, onPick: (Int) -> Unit,
) {
    if (LocalAureaMin.current) {
        MinLine(label, modifier, enabled = enabled, keySlot = false) { MinChoice(label, options, selected, tag, enabled, onPick) }
        return
    }
    Row(modifier.fillMaxWidth().heightIn(min = FxRow.List).padding(end = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        AmLabel(label)
        // ~210 dp de caixa: até 24 letras somadas em no máximo quatro botões.
        val short = options.size <= 4 && options.sumOf { it.length } <= 24 && options.all { it.length * options.size <= 30 }
        if (short) FxSegmented(options, selected, onPick, Modifier.weight(1f).semantics { contentDescription = label }, enabled = enabled, tag = tag)
        else FxDropdownBox(
            text = options.getOrElse(selected) { "—" },
            entries = options.mapIndexed { i, o -> MenuEntry.Item(o, selected = i == selected, tag = "$tag.$i") { onPick(i) } },
            modifier = Modifier.weight(1f), enabled = enabled, tag = tag,
            contentDescription = "$label: ${options.getOrElse(selected) { "—" }}",
        )
    }
}

/** A escolha sem caixa: poucas e curtas em palavras lado a lado; muitas, a atual com ⌄. */
@Composable
internal fun androidx.compose.foundation.layout.RowScope.MinChoice(label: String, options: List<String>, selected: Int, tag: String, enabled: Boolean = true, onPick: (Int) -> Unit) {
    val short = options.size <= 4 && options.sumOf { it.length } + options.size * 2 <= 26
    if (short) FxSegmented(options, selected, onPick, Modifier.semantics { contentDescription = label }, enabled = enabled, tag = tag)
    else FxDropdownBox(
        text = options.getOrElse(selected) { "—" },
        entries = options.mapIndexed { i, o -> MenuEntry.Item(o, selected = i == selected, tag = "$tag.$i") { onPick(i) } },
        modifier = Modifier.weight(1.1f), enabled = enabled, tag = tag,
        contentDescription = "$label: ${options.getOrElse(selected) { "—" }}",
    )
}

/**
 * Escolha de uma opção nos dois visuais: linha do AM no fluxo novo; fora dele, o título (quando
 * há) e as fichas de sempre, com as mesmas testTags ("$tag.<k>").
 */
@Composable
internal fun KitChoice(label: String, options: List<String>, selected: Int, tag: String, titled: Boolean = true, onPick: (Int) -> Unit) {
    if (LocalAmParams.current) { AmChoiceRow(label, options, selected, tag, onPick = onPick); return }
    if (titled) KitTitle(label)
    ChipRow { options.forEachIndexed { i, o -> KitChip(o, on = i == selected, Modifier.testTag("$tag.$i")) { onPick(i) } } }
}

/** Linha que abre outra tela ou faz uma ação: ícone, nome, o valor atual e ›. */
@Composable
internal fun AmNavRow(glyph: Char?, label: String, tag: String, value: String? = null, enabled: Boolean = true, danger: Boolean = false, chevron: Boolean = true, onClick: () -> Unit) {
    val ink = when { !enabled -> AureaColors.FxDisabledText; danger -> AureaColors.Danger; else -> AureaColors.Text }
    if (LocalAureaMin.current) {
        Row(
            Modifier.fillMaxWidth().heightIn(min = MinDims.Line).testTag(tag)
                .semantics(mergeDescendants = true) { role = Role.Button; if (value != null) stateDescription = value }
                .tocavel(enabled = enabled, shrink = 1f, onClick = onClick).padding(horizontal = MinDims.Side),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(vertical = 6.dp),
                style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = androidx.compose.ui.text.font.FontWeight.W600, color = ink)))
            if (value != null) Text(value, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(0.9f).padding(start = 8.dp), textAlign = androidx.compose.ui.text.style.TextAlign.End,
                style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Muted)))
            if (chevron) { Spacer(Modifier.width(8.dp)); CupertinoIcon(CupertinoGlyph.ChevronRight, 12.dp, AureaColors.Muted) }
        }
        return
    }
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 6.dp, vertical = 3.dp).heightIn(min = FxRow.List).clip(RoundedCornerShape(AureaSkin.radius(5.dp)))
            .background(AureaColors.FxLowSurface).testTag(tag)
            .semantics(mergeDescendants = true) { role = Role.Button; if (value != null) stateDescription = value }
            .tocavel(enabled = enabled, shrink = 1f, onClick = onClick).padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (glyph != null) {
            CupertinoIcon(glyph, 17.dp, if (enabled && !danger) AureaColors.Accent else ink)
            Spacer(Modifier.width(10.dp))
        }
        Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(vertical = 6.dp),
            style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = ink)))
        if (value != null) Text(value, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(0.8f, fill = false).padding(start = 8.dp),
            style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.FxTipText)))
        if (chevron) { Spacer(Modifier.width(8.dp)); CupertinoIcon(CupertinoGlyph.ChevronRight, 12.dp, AureaColors.FxListIcon) }
    }
}

/** Botão numa fileira (ícone em cima, nome embaixo): 54 de altura, divide a largura. */
@Composable
internal fun AmTile(glyph: Char, label: String, tag: String, locked: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val ink = if (locked) AureaColors.FxDisabledText else AureaColors.Text
    Column(
        modifier.heightIn(min = 54.dp).clip(RoundedCornerShape(AureaSkin.radius(5.dp))).background(if (LocalAureaMin.current) Color.Transparent else AureaColors.FxLowSurface).testTag(tag)
            .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = label }
            .tocavel(enabled = !locked, shrink = 1f, onClick = onClick).padding(horizontal = 4.dp, vertical = 7.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(4.dp, Alignment.CenterVertically),
    ) {
        CupertinoIcon(glyph, if (LocalAureaMin.current) 21.dp else 18.dp, if (locked || LocalAureaMin.current) ink else AureaColors.Accent)
        Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis,
            style = AureaType.Base.merge(TextStyle(fontSize = 11.5.sp, lineHeight = 13.sp, color = ink, textAlign = androidx.compose.ui.text.style.TextAlign.Center)))
    }
}

/** Liga e desliga soltos, um ao lado do outro (membros do IK, ossos): ficha baixa do AM. */
@Composable
internal fun AmChip(label: String, on: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val shape = RoundedCornerShape(AureaSkin.radius(5.dp))
    if (LocalAureaMin.current) {
        Column(modifier.heightIn(min = FxRow.List).semantics(mergeDescendants = true) { role = Role.Button; toggleableState = ToggleableState(on) }
            .tocavel(shrink = 0.96f, role = null, onClick = onClick).padding(horizontal = 8.dp),
            horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
            Spacer(Modifier.height(8.dp))
            Text(label, maxLines = 1, style = com.aurea.aurea.ui.ds.minText(on, 13f))
            Spacer(Modifier.height(3.dp))
            MinDot(on)
        }
        return
    }
    Box(
        modifier.heightIn(min = FxRow.List)
            .semantics(mergeDescendants = true) { role = Role.Button; toggleableState = ToggleableState(on) }
            .tocavel(shrink = 1f, role = null, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Box(Modifier.height(34.dp).clip(shape).background(if (on) AureaColors.FxSegmentPick else AureaColors.FxLowSurface).padding(horizontal = 12.dp),
            contentAlignment = Alignment.Center) {
            Text(label, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = FxRow.LabelText, color = if (on) AureaColors.Accent else AureaColors.Text)))
        }
    }
}
