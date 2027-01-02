package com.aurea.aurea.ui.ds

import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.CupertinoGlyph
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.setProgress
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.draw.rotate
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.relocation.BringIntoViewRequester
import androidx.compose.foundation.relocation.bringIntoViewRequester
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDirection
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.ExpressionLook
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// EFEITOS E 3D SEM CAIXAS (aprovado pelo dono em 31/12/2026). Uma regra só: nada de
// caixa dentro de caixa. O escolhido é texto claro com a BOLINHA da marca embaixo; o
// resto fica apagado. O ajuste é nome e valor em cima, a régua do Aurea embaixo e o ◆
// da própria linha na ponta. Vale só dentro de [AureaMin] (Efeitos e 3D do celular e
// do tablet); o Aurea PC e o modo Edição seguem como eram. Par do iOS: AureaMinimal.swift.
// =============================================================================

/** Ligado dentro dos painéis de Efeitos e 3D: as peças comuns desenham sem caixa. */
val LocalAureaMin = compositionLocalOf { false }

/** O trilho está à esquerda (Efeitos): o ◆ dele vale para a linha tocada, e as linhas ficam numa altura só, sem ◆ próprio. */
val LocalMinTrail = compositionLocalOf { false }

/** Tinta do nome da linha: sem o ◆ ao lado, o ajuste que tem keyframe vem na cor da marca. */
@Composable
private fun minNameInk(selected: Boolean, look: KeyframeLook): Color =
    if (LocalMinTrail.current && look != KeyframeLook.None) AureaSkin.brand else minInk(selected)

@Composable
fun AureaMin(on: Boolean = AureaSkin.on, content: @Composable () -> Unit) {
    if (!on) { content(); return }
    CompositionLocalProvider(LocalAureaMin provides true, content = content)
}

/** Uma folha comum (teclado, seletor) aberta de dentro: ela mantém o desenho dela. */
@Composable
fun AureaMinOff(content: @Composable () -> Unit) = CompositionLocalProvider(LocalAureaMin provides false, content = content)

object MinDims {
    val Side: Dp = 14.dp
    val Head: Dp = 26.dp
    val Ruler: Dp = 30.dp
    val Line: Dp = 48.dp
    val Key: Dp = 44.dp
    val Tabs: Dp = 44.dp
    val Thumb: Dp = 56.dp
    val Dot: Dp = 5.dp
    /** O trilho de Efeitos e a folga entre ele e o conteúdo. */
    val Trail: Dp = 46.dp
    val TrailGap: Dp = 8.dp
    val TrailLine: Dp = 44.dp
}

/** A margem de começo da linha: ao lado do trilho ela é menor. */
@Composable
private fun minSide(): Dp = if (LocalMinTrail.current) MinDims.TrailGap else MinDims.Side

/** Tinta do que está escolhido e do que não está. */
internal fun minInk(on: Boolean): Color = if (on) AureaColors.Text else AureaColors.Muted

internal fun minText(on: Boolean, size: Float = 14f): TextStyle =
    AureaType.Base.merge(TextStyle(fontSize = size.sp, fontWeight = if (on) FontWeight.W700 else FontWeight.W500, color = minInk(on)))

/** A bolinha da marca. Desligada guarda o lugar, para nada pular. */
@Composable
fun MinDot(on: Boolean, modifier: Modifier = Modifier) {
    Box(modifier.size(MinDims.Dot).background(if (on) AureaSkin.brand else Color.Transparent, CircleShape))
}

class MinTab(val id: String, val label: String, val tag: String)

/** As abas: palavras que correm para o lado; a aberta fica clara, com a bolinha embaixo. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun MinTabs(tabs: List<MinTab>, selected: String?, onTab: (String) -> Unit, modifier: Modifier = Modifier, size: Float = 14.5f, height: Dp = MinDims.Tabs, edge: Dp = 4.dp) {
    Row(
        modifier.fillMaxWidth().height(height).horizontalScroll(rememberScrollState()).selectableGroup().padding(horizontal = edge),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        tabs.forEach { tab ->
            val on = tab.id == selected
            val into = remember(tab.id) { BringIntoViewRequester() }
            LaunchedEffect(on) { if (on) into.bringIntoView() }
            Column(
                Modifier.fillMaxHeight().widthIn(min = 44.dp).bringIntoViewRequester(into).testTag(tab.tag)
                    .semantics(mergeDescendants = true) { this.selected = on; role = Role.Tab }
                    .tocavel(shrink = 0.96f, role = null) { onTab(tab.id) }
                    .padding(horizontal = 10.dp),
                horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
            ) {
                Spacer(Modifier.height(MinDims.Dot + 3.dp))
                Text(tab.label, maxLines = 1, style = minText(on, size))
                Spacer(Modifier.height(3.dp))
                MinDot(on)
            }
        }
    }
}

/** O ◆ da linha: cheio = keyframe aqui; contorno na marca = animado; contorno apagado = nenhum. */
@Composable
fun MinKey(look: KeyframeLook, label: String, tag: String, onClick: () -> Unit, modifier: Modifier = Modifier, enabled: Boolean = true) {
    val action = stringResource(if (look == KeyframeLook.KeyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui)
    Box(
        modifier.size(MinDims.Key).testTag(tag).alpha(if (enabled) 1f else 0.4f)
            .semantics { contentDescription = "$action · $label"; if (!enabled) disabled() }
            .tocavel(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Canvas(Modifier.size(13.dp)) {
            val w = 1.5.dp.toPx()
            val i = w / 2f
            val p = Path().apply {
                moveTo(size.width / 2f, i); lineTo(size.width - i, size.height / 2f)
                lineTo(size.width / 2f, size.height - i); lineTo(i, size.height / 2f); close()
            }
            when (look) {
                KeyframeLook.KeyHere -> { drawPath(p, AureaSkin.brand); drawPath(p, AureaSkin.brand, style = Stroke(w, join = StrokeJoin.Round)) }
                KeyframeLook.Animated -> drawPath(p, AureaSkin.brand, style = Stroke(w, join = StrokeJoin.Round))
                KeyframeLook.None -> drawPath(p, AureaColors.Muted.copy(alpha = 0.6f), style = Stroke(w, join = StrokeJoin.Round))
            }
        }
    }
}

/**
 * O AJUSTE: nome à esquerda e valor à direita (texto puro), a régua embaixo e o ◆ na ponta.
 * Sem [onKey] o lugar do ◆ fica vazio, para as réguas terem a mesma largura. [values] troca o
 * valor único por um conteúdo próprio (os eixos de um ponto).
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun MinParam(
    label: String,
    value: String,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    enabled: Boolean = true,
    look: KeyframeLook = KeyframeLook.None,
    onKey: (() -> Unit)? = null,
    keyTag: String = "min.key",
    expression: ExpressionLook = ExpressionLook.None,
    aux: String? = null,
    onLabel: () -> Unit = {},
    onLabelLong: (() -> Unit)? = null,
    onLabelDouble: (() -> Unit)? = null,
    onValue: (() -> Unit)? = null,
    values: (@Composable RowScope.() -> Unit)? = null,
    ruler: @Composable (Modifier) -> Unit,
) {
    if (LocalMinTrail.current && values == null) {
        // Ao lado do trilho: nome, régua e valor na mesma altura.
        Row(modifier.fillMaxWidth().height(MinDims.TrailLine).padding(start = MinDims.TrailGap, end = 12.dp).alpha(if (enabled) 1f else 0.45f),
            verticalAlignment = Alignment.CenterVertically) {
            Row(
                Modifier.width(92.dp).fillMaxHeight().combinedClickable(
                    interactionSource = remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button,
                    onLongClick = onLabelLong, onDoubleClick = onLabelDouble, onClick = onLabel,
                ),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false),
                    style = minText(selected, 13f).copy(color = minNameInk(selected, look), lineHeight = 15.sp))
                if (expression != ExpressionLook.None) ExpressionBadge(expression, Modifier.padding(start = 4.dp))
            }
            ruler(Modifier.weight(1f).padding(start = 6.dp).height(MinDims.Ruler))
            Box(
                Modifier.fillMaxHeight().widthIn(min = 58.dp)
                    .then(if (onValue != null) Modifier.tocavel(enabled = enabled, shrink = 0.96f, onClick = onValue) else Modifier),
                contentAlignment = Alignment.CenterEnd,
            ) {
                Text(if (aux.isNullOrEmpty()) value else "$aux $value", maxLines = 1,
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600, color = AureaColors.Text,
                        textAlign = TextAlign.End, fontFeatureSettings = "tnum", textDirection = TextDirection.Ltr)))
            }
        }
        return
    }
    Row(
        modifier.fillMaxWidth().height(MinDims.Head + MinDims.Ruler).padding(start = minSide()).alpha(if (enabled) 1f else 0.45f),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Row(Modifier.fillMaxWidth().height(MinDims.Head), verticalAlignment = Alignment.CenterVertically) {
                Row(
                    Modifier.weight(1f).fillMaxHeight().combinedClickable(
                        interactionSource = remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button,
                        onLongClick = onLabelLong, onDoubleClick = onLabelDouble, onClick = onLabel,
                    ),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false), style = minText(selected, 13.5f).copy(color = minNameInk(selected, look), fontWeight = if (selected) FontWeight.W600 else FontWeight.W500))
                    if (expression != ExpressionLook.None) ExpressionBadge(expression, Modifier.padding(start = 6.dp))
                }
                if (values != null) values()
                else Text(
                    if (aux.isNullOrEmpty()) value else "$aux $value", maxLines = 1,
                    modifier = Modifier.fillMaxHeight().widthIn(min = 56.dp)
                        .then(if (onValue != null) Modifier.tocavel(enabled = enabled, shrink = 0.96f, onClick = onValue) else Modifier)
                        .padding(start = 10.dp, top = 4.dp),
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.5.sp, fontWeight = FontWeight.W600, color = AureaColors.Text,
                        textAlign = TextAlign.End, fontFeatureSettings = "tnum", textDirection = TextDirection.Ltr)),
                )
            }
            ruler(Modifier.fillMaxWidth().height(MinDims.Ruler))
        }
        if (LocalMinTrail.current) Spacer(Modifier.width(MinDims.Side))
        else if (onKey != null) MinKey(look, label, keyTag, onKey, enabled = enabled) else Spacer(Modifier.width(MinDims.Key))
    }
}

/** Linha de um valor só (interruptor, cor, escolha): nome à esquerda, controle à direita e o ◆ na ponta. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun MinLine(
    label: String,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    enabled: Boolean = true,
    look: KeyframeLook = KeyframeLook.None,
    onKey: (() -> Unit)? = null,
    keyTag: String = "min.key",
    expression: ExpressionLook = ExpressionLook.None,
    /** Falso: a linha é mais larga e o controle encosta na ponta (telas sem keyframe). */
    keySlot: Boolean = true,
    onLabel: (() -> Unit)? = null,
    onLabelLong: (() -> Unit)? = null,
    control: @Composable RowScope.() -> Unit,
) {
    Row(
        modifier.fillMaxWidth().heightIn(min = if (LocalMinTrail.current) MinDims.TrailLine else MinDims.Line).padding(start = minSide()).alpha(if (enabled) 1f else 0.45f),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Row(
            Modifier.weight(1f).heightIn(min = MinDims.Line).then(
                if (onLabel != null || onLabelLong != null) Modifier.combinedClickable(
                    interactionSource = remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button,
                    onLongClick = onLabelLong, onClick = { onLabel?.invoke() },
                ) else Modifier,
            ),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(label, maxLines = 2, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false), style = minText(selected, 13.5f).copy(color = minNameInk(selected, look), fontWeight = if (selected) FontWeight.W600 else FontWeight.W500))
            if (expression != ExpressionLook.None) ExpressionBadge(expression, Modifier.padding(start = 6.dp))
        }
        Spacer(Modifier.width(10.dp))
        control()
        val bar = LocalMinTrail.current
        if (onKey != null && !bar) MinKey(look, label, keyTag, onKey, enabled = enabled)
        else Spacer(Modifier.width(if (keySlot && !bar) MinDims.Key else MinDims.Side))
    }
}

/**
 * Um item de fileira: a figura solta ([content]), o nome e a bolinha. [dim] = desligado.
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun MinItem(
    label: String,
    on: Boolean,
    modifier: Modifier = Modifier,
    width: Dp = MinDims.Thumb + 8.dp,
    figure: Dp = MinDims.Thumb,
    dim: Boolean = false,
    enabled: Boolean = true,
    lines: Int = 1,
    dot: Boolean = true,
    bring: Boolean = true,
    onLongClick: (() -> Unit)? = null,
    onClick: (() -> Unit)?,
    content: @Composable () -> Unit,
) {
    val into = remember { BringIntoViewRequester() }
    LaunchedEffect(on) { if (on && bring) into.bringIntoView() }
    Column(
        (if (width == Dp.Unspecified) modifier.widthIn(min = figure + 8.dp, max = 118.dp) else modifier.width(width)).bringIntoViewRequester(into)
            .semantics(mergeDescendants = true) { selected = on; contentDescription = label; if (onClick != null) role = Role.Button }
            .then(if (onClick != null) Modifier.tocavel(enabled = enabled, shrink = 0.96f, onLongClick = onLongClick, onClick = onClick) else Modifier),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(figure), contentAlignment = Alignment.Center) {
            Box(Modifier.size(figure).alpha(if (dim) 0.3f else 1f), contentAlignment = Alignment.Center) { content() }
            if (dim) CupertinoIcon(CupertinoGlyph.EyeSlash, 22.dp, AureaColors.Text)
        }
        Spacer(Modifier.height(5.dp))
        Text(label, maxLines = lines, minLines = lines, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center,
            style = minText(on, 11.5f).copy(lineHeight = 13.5.sp), modifier = if (width == Dp.Unspecified) Modifier else Modifier.fillMaxWidth())
        if (dot) { Spacer(Modifier.height(4.dp)); MinDot(on) }
    }
}

/** O que só o trilho de Efeitos tem: os menus de copiar e ⋯ e o "+" do pé. Nulo = sem o botão. */
class MinTrail(val copy: List<MenuEntry>?, val more: List<MenuEntry>?, val onAdd: (() -> Unit)? = null)

/** A miniatura em folha do trilho: dois cantos opostos bem redondos. */
val MinLeaf = androidx.compose.foundation.shape.RoundedCornerShape(topStart = 11.dp, topEnd = 4.dp, bottomEnd = 11.dp, bottomStart = 4.dp)

/**
 * O TRILHO de Efeitos (01/01/2027, escolhido pelo dono): ◆ · curva · copiar · ⋯ e, no pé, adicionar.
 * Sem fundo; o ◆ e a curva valem para o ajuste tocado. [curveOpen] põe a bolinha embaixo da curva.
 * O que não vale fica apagado, no mesmo lugar. Par do iOS: `MinTrailRail` (AureaMinimal.swift).
 */
@Composable
fun MinTrailRail(
    trail: MinTrail,
    look: KeyframeLook,
    onKey: (() -> Unit)?,
    onKeyLong: (() -> Unit)?,
    onCurve: (() -> Unit)?,
    curveOpen: Boolean = false,
    onInvert: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    val here = look == KeyframeLook.KeyHere
    Column(modifier.width(MinDims.Trail).fillMaxHeight().testTag("panel.trail"), horizontalAlignment = Alignment.CenterHorizontally) {
        TrailKey("panel.rail.keyframe", stringResource(if (here) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui), onKey, onKeyLong) {
            Canvas(Modifier.size(17.dp)) {
                val w = 1.8.dp.toPx()
                val p = Path().apply {
                    moveTo(size.width / 2f, w / 2f); lineTo(size.width - w / 2f - 1.dp.toPx(), size.height / 2f)
                    lineTo(size.width / 2f, size.height - w / 2f); lineTo(w / 2f + 1.dp.toPx(), size.height / 2f); close()
                }
                val ink = if (look == KeyframeLook.None) AureaColors.Text else AureaSkin.brand
                if (here) drawPath(p, ink)
                drawPath(p, ink, style = Stroke(w, join = StrokeJoin.Round))
            }
        }
        TrailKey("panel.rail.curve", stringResource(R.string.panel_curva), onCurve, dot = curveOpen) {
            Canvas(Modifier.size(20.dp)) {
                val r = 2.1.dp.toPx()
                val p = Path().apply {
                    moveTo(r, size.height - 3.dp.toPx())
                    cubicTo(size.width * .6f, size.height - 3.dp.toPx(), size.width * .4f, 2.dp.toPx(), size.width - 1.dp.toPx(), 2.dp.toPx())
                }
                drawPath(p, AureaColors.Text, style = Stroke(1.8.dp.toPx(), cap = androidx.compose.ui.graphics.StrokeCap.Round))
                drawCircle(AureaSkin.brand, r, androidx.compose.ui.geometry.Offset(r, size.height - 3.dp.toPx()))
            }
        }
        TrailMenu("panel.rail.copy", stringResource(R.string.amin_copy_paste), trail.copy) { CupertinoIcon(CupertinoGlyph.DocOnDoc, 21.dp, AureaColors.Text) }
        if (onInvert != null || curveOpen) TrailKey("curve.reverse", stringResource(R.string.om_curve_reverse), onInvert) {
            CupertinoIcon(CupertinoGlyph.ArrowRightArrowLeft, 19.dp, AureaColors.Text)
        }
        TrailMenu("panel.rail.more", stringResource(R.string.edit_more), trail.more) { CupertinoIcon(CupertinoGlyph.Ellipsis, 22.dp, AureaColors.Text) }
        if (trail.onAdd != null) {
            val label = stringResource(R.string.panel_adicionar_efeito)
            Box(
                Modifier.padding(bottom = 10.dp).size(MinDims.Trail, 44.dp).testTag("aurea.effects.add").semantics { contentDescription = label; role = Role.Button }
                    .tocavel(onClick = trail.onAdd),
                contentAlignment = Alignment.Center,
            ) {
                Box(Modifier.size(38.dp).background(AureaSkin.brand, AureaSkin.PlayShape), contentAlignment = Alignment.Center) {
                    CupertinoIcon(CupertinoGlyph.Plus, 20.dp, Color.White)
                }
            }
        }
    }
}

@Composable
private fun androidx.compose.foundation.layout.ColumnScope.TrailKey(
    tag: String, label: String, onClick: (() -> Unit)?, onLong: (() -> Unit)? = null, dot: Boolean = false, icon: @Composable () -> Unit,
) {
    Column(
        Modifier.weight(1f).heightIn(max = 60.dp).fillMaxWidth().testTag(tag).alpha(if (onClick != null) 1f else 0.28f)
            .semantics { contentDescription = label; if (dot) selected = true; if (onClick == null) disabled() }
            .then(if (onClick != null) Modifier.tocavel(onLongClick = onLong, onClick = onClick) else Modifier),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
    ) {
        icon()
        if (dot) { Spacer(Modifier.height(4.dp)); MinDot(true) }
    }
}

@Composable
private fun androidx.compose.foundation.layout.ColumnScope.TrailMenu(tag: String, label: String, entries: List<MenuEntry>?, icon: @Composable () -> Unit) {
    var open by remember { mutableStateOf(false) }
    val ready = entries?.any { it is MenuEntry.Item && it.enabled } == true
    TrailKey(tag, label, if (ready) ({ open = true }) else null) {
        Box { icon(); AnchoredMenu(open, { open = false }, entries.orEmpty(), tag = "$tag.menu") }
    }
}

/** Quanto vale um risco: a faixa inteira em ~120 riscos ou o passo da linha, o que for mais fino. */
internal fun minRulerStep(unitsPerDp: Float, lo: Float, hi: Float, decimals: Int): Float {
    val least = Math.pow(10.0, -decimals.toDouble()).toFloat()
    val raw = kotlin.math.abs(unitsPerDp) * 5.5f
    val power = Math.pow(10.0, kotlin.math.floor(kotlin.math.log10(raw.coerceAtLeast(1e-6f).toDouble()))).toFloat()
    val nice = listOf(5f, 2f, 1f).map { it * power }.first { it <= raw * 1.0001f }.coerceAtLeast(least)
    if (!lo.isFinite() || !hi.isFinite() || hi <= lo) return nice
    return minOf(nice, FxParamMath.sliderRulerStep(lo, hi, least)).coerceAtLeast(least)
}

/** A régua do Aurea das linhas do 3D e das propriedades, com o valor também para o leitor de tela. */
@Composable
fun MinRuler(
    label: String, value: Float, unitsPerDp: Float, min: Float, max: Float, decimals: Int, format: (Float) -> String,
    onStart: () -> Unit, onValue: (Float) -> Unit, onEnd: () -> Unit, modifier: Modifier = Modifier, enabled: Boolean = true, snaps: List<Float> = listOf(0f),
) {
    val finite = min.isFinite() && max.isFinite() && max > min
    FxRuler(
        value = if (value.isNaN()) 0f else value.coerceIn(min, max), step = minRulerStep(unitsPerDp, min, max, decimals), min = min, max = max,
        onStart = onStart, onValue = { onValue(it.coerceIn(min, max)) }, onEnd = onEnd,
        modifier = modifier.semantics {
            contentDescription = label
            stateDescription = format(value)
            if (finite && !value.isNaN()) progressBarRangeInfo = ProgressBarRangeInfo(value.coerceIn(min, max), min..max)
            if (!enabled) disabled() else setProgress { next ->
                if (!next.isFinite()) return@setProgress false
                onStart(); onValue(next.coerceIn(min, max)); onEnd(); true
            }
        },
        enabled = enabled, snaps = snaps.filter { it.isFinite() && it >= min && it <= max }.distinct(), limits = finite,
    )
}

/** Uma linha que abre o que é dela logo abaixo: nome, o valor de agora e a seta. */
@Composable
fun MinFold(label: String, value: String?, tag: String, open: Boolean, onOpen: (Boolean) -> Unit, content: @Composable androidx.compose.foundation.layout.ColumnScope.() -> Unit) {
    val turn by androidx.compose.animation.core.animateFloatAsState(if (open) 90f else 0f, androidx.compose.animation.core.tween(180), label = "fold")
    val a11y = stringResource(if (open) R.string.fxui_a11y_section_collapse else R.string.fxui_a11y_section_expand, label)
    Column(Modifier.fillMaxWidth()) {
        Row(
            Modifier.fillMaxWidth().heightIn(min = MinDims.Line).testTag(tag).semantics(mergeDescendants = true) { contentDescription = a11y; if (value != null) stateDescription = value }
                .tocavel(shrink = 1f) { onOpen(!open) }.padding(horizontal = MinDims.Side),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f), style = minText(open, 13.5f).copy(fontWeight = if (open) FontWeight.W700 else FontWeight.W600, color = AureaColors.Text))
            if (value != null) Text(value, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1.2f).padding(start = 8.dp), style = minText(false, 13f), textAlign = TextAlign.End)
            Spacer(Modifier.width(8.dp))
            CupertinoIcon(CupertinoGlyph.ChevronRight, 12.dp, AureaColors.Muted, Modifier.rotate(turn))
        }
        if (open) Column(Modifier.fillMaxWidth().padding(bottom = 6.dp), content = content)
    }
}

/** Fileira que corre para o lado (materiais, ambientes, formas). */
@Composable
fun MinStrip(modifier: Modifier = Modifier, gap: Dp = 8.dp, content: @Composable RowScope.() -> Unit) {
    Row(modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 10.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(gap), content = content)
}

/** Dentro de uma [MinStrip] que já rola: as grades de materiais viram pedaços da mesma fileira. */
val LocalInMinStrip = compositionLocalOf { false }
