package com.aurea.aurea.editor.panels

import androidx.compose.animation.core.Easing
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animate
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.graphics.Shape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.ParamType
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.ds.ParamRowColors
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlin.math.abs
import kotlin.math.max

// =============================================================================
//  SEÇÕES, DICAS E DESLIZAR PARA APAGAR no cartão de efeito (P1-4 e P2-9 da
//  especificação de 2026-10-14). O motor declara as seções (`ParamSection`):
//  título recolhível, interruptor opcional (o Bool que liga a seção) e a dica
//  (ⓘ) acima de um parâmetro. A ORDEM da tela é regra compartilhada com o iOS
//  (`fxEffectLayout`, EffectsHuman.swift): linhas soltas primeiro, depois as
//  seções pelo ordinal, cada uma com os parâmetros na ordem dos índices.
// =============================================================================

/** Uma seção do cartão: título, interruptor (o Bool que liga a seção), estado e linhas. */
@Immutable
internal data class FxSection(
    val ordinal: Int,
    val id: String,
    val label: String,
    val toggle: ParamSlot?,
    val open: Boolean,
    val params: List<ParamSlot>,
)

/** O corpo do cartão: linhas soltas (principais + "Avançado") e as seções. */
@Immutable
internal data class FxLayout(val main: List<ParamSlot>, val advanced: List<ParamSlot>, val sections: List<FxSection>) {
    /** Todas as linhas, na ordem da tela (o interruptor conta antes da sua seção). */
    val all: List<ParamSlot> get() = main + advanced + sections.flatMap { listOfNotNull(it.toggle) + it.params }
    val isEmpty: Boolean get() = main.isEmpty() && advanced.isEmpty() && sections.isEmpty()
}

/**
 * Monta o corpo do cartão a partir dos parâmetros VISÍVEIS. Efeito sem seção:
 * o de sempre (principais e "Avançado", [splitPrincipal]). Com seção: as linhas
 * soltas na ordem dos índices e cada seção (com pelo menos uma linha além do
 * interruptor) na ordem do ordinal — as seções substituem o "Avançado".
 * Os estúdios de cor trazem os controles principais para o topo e mantêm os demais nas seções.
 */
internal fun effectLayout(typeId: Int, visible: List<ParamSlot>): FxLayout {
    if (visible.none { it.section > 0 }) {
        val (main, rest) = splitPrincipal(typeId, visible)
        return FxLayout(main, rest, emptyList())
    }
    val quickControls = if (typeId == areaDeepLightEffectType) {
        listOf(12, 0)
    } else {
        colorStudioPrincipal(typeId)
    }
    val remaining = if (quickControls.isEmpty()) visible else visible.filterNot { it.index in quickControls }
    val loose = remaining.filter { it.section <= 0 }.sortedBy { it.index }
    val groups = remaining.filter { it.section > 0 }.groupBy { it.section }.toSortedMap()
    val ordered = if (typeId == areaDeepLightEffectType) {
        groups.entries.sortedBy { it.value.first().sectionId != "vfx_maps" }
    } else groups.entries.toList()
    val sections = ordered.mapNotNull { (ordinal, members) ->
        val head = members.first()
        val toggle = members.firstOrNull { it.index == head.sectionToggle && it.type == ParamType.BOOL }
        val rows = members.filter { it.index != head.sectionToggle }.sortedBy { it.index }
        if (rows.isEmpty()) null else FxSection(ordinal, head.sectionId, head.sectionLabel, toggle, head.sectionOpen, rows)
    }
    if (quickControls.isEmpty()) return FxLayout(loose, emptyList(), sections)
    val byIndex = visible.associateBy { it.index }
    return FxLayout(quickControls.mapNotNull { byIndex[it] }, loose, sections)
}

/** A seção [ordinal] que contém o parâmetro [param] e está recolhida (0 = nenhuma). */
internal fun closedSectionOf(layout: FxLayout, param: Int): Int =
    layout.sections.firstOrNull { s -> !s.open && (s.params.any { it.index == param } || s.toggle?.index == param) }?.ordinal ?: 0

/**
 * Ponto que ganha ALÇA no palco quando é o parâmetro ativo: Point2D (ou os X/Y
 * de um Point3D) medido em FRAÇÃO da camada (`kParamRelative`) e visível.
 * Deslocamentos e escalas XY (pixels, %) não são posições: sem alça.
 */
internal fun stagePointEligible(type: Int, flags: Int): Boolean =
    (type == ParamType.POINT2D || type == ParamType.POINT3D) &&
        (flags and ParamType.FLAG_RELATIVE) != 0 && (flags and ParamType.FLAG_HIDDEN) == 0

/**
 * Deslizar para a ESQUERDA apaga o efeito quando o dedo passa de 35 % da
 * largura do cartão (nunca menos que [minPx]); para a direita não faz nada.
 */
internal fun fxSwipeCommits(dx: Float, width: Float, minPx: Float): Boolean =
    dx < 0f && -dx >= max(minPx, width * 0.35f)

/**
 * 0.3.6 (sidebar): o deslizar só toma o dedo quando o movimento, ao passar da
 * folga do toque, é mais horizontal que vertical (o mesmo eixo travado do iOS).
 * Vertical (ou empate) fica com a rolagem da lista. Par: `fxSwipeIsHorizontal` (Swift).
 */
internal fun fxSwipeIsHorizontal(dx: Float, dy: Float): Boolean =
    dx.isFinite() && dy.isFinite() && abs(dx) > abs(dy)

/** A curva padrão do Android (AccelerateDecelerate): `cos((t + 1)π)/2 + 0,5`. Seta da seção e abertura dos controles. */
internal val FxAccelDecel = Easing { t -> (kotlin.math.cos((t + 1.0) * Math.PI) / 2.0 + 0.5).toFloat() }

/** O nome da seção: os do motor, menos os que têm texto próprio do app. */
@Composable
internal fun fxSectionTitle(section: FxSection): String = when (section.id) {
    "particle_emission" -> stringResource(R.string.particle_emission)
    "particle_life" -> stringResource(R.string.particle_life)
    "particle_air" -> stringResource(R.string.particle_air)
    "particle_detail" -> stringResource(R.string.particle_detail)
    "particle_connections" -> stringResource(R.string.particle_connections)
    "repeat_distribution" -> stringResource(R.string.repeat_distribution)
    "repeat_variation" -> stringResource(R.string.repeat_variation)
    "repeat_proximity" -> stringResource(R.string.repeat_proximity)
    "repeat_stagger" -> stringResource(R.string.repeat_stagger)
    "repeat_colors" -> stringResource(R.string.repeat_colors)
    "repeat_data" -> stringResource(R.string.repeat_data)
    else -> section.label
}

/**
 * Cabeçalho de SEÇÃO da referência (`effect_setting_static_section`, 43 dp):
 * faixa «superfície baixa» de 40 colada embaixo (3 de folga em cima), seta de 20
 * no texto a 30 % que gira 0→90° em 300 ms acelera-desacelera, título 14 regular
 * (margem 13) e o interruptor opcional (margem 20). A contagem "N ajustes" quando
 * recolhida é extra do AUREA. Tocar na faixa abre/recolhe; o interruptor escreve
 * o Bool (um passo de desfazer).
 * testTags `effects.section.<efeito>.<ordinal>` e `effects.section.toggle.<efeito>.<ordinal>` (iguais no iOS);
 * o "Avançado" usa [tag] `effects.section.<efeito>.advanced`.
 */
@Composable
internal fun FxSectionHeader(
    effectId: Int,
    section: FxSection,
    toggleLabel: String,
    toggleOn: Boolean,
    onOpen: (Boolean) -> Unit,
    onToggle: (Boolean) -> Unit,
    tag: String = "effects.section.$effectId.${section.ordinal}",
    toggleEnabled: Boolean = true,
) {
    val title = fxSectionTitle(section)
    val angle by animateFloatAsState(
        if (section.open) 90f else 0f, tween(300, easing = FxAccelDecel), label = "secao",
    )
    val rtl = LocalLayoutDirection.current == LayoutDirection.Rtl
    val a11y = stringResource(
        if (section.open) R.string.fxui_a11y_section_collapse else R.string.fxui_a11y_section_expand, title,
    )
    val count = section.params.size
    val countText = if (count == 1) stringResource(R.string.ds_1_ajuste) else stringResource(R.string.ds_adjustment_count, count)
    // 1.0.8: a altura da seção vem do FxParamMath (42 = 2 de respiro + faixa de 40), par do iOS.
    Column(Modifier.fillMaxWidth().height(com.aurea.aurea.ui.ds.FxRow.Section)) {
        Spacer(Modifier.height(com.aurea.aurea.ui.ds.FxRow.Section - 40.dp))
        Row(
            Modifier
                .fillMaxWidth()
                .height(40.dp)
                .background(AureaColors.FxLowSurface),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Row(
                Modifier
                    .weight(1f)
                    .height(40.dp)
                    .testTag(tag)
                    .semantics {
                        contentDescription = a11y
                        role = Role.Button
                        if (!section.open) stateDescription = countText
                    }
                    .tocavel(shrink = 1f) { onOpen(!section.open) }
                    .padding(start = 6.dp, end = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                CupertinoIcon(
                    CupertinoGlyph.ChevronRight, 20.dp, AureaColors.Text.copy(alpha = 0.3f),
                    Modifier.graphicsLayer { rotationZ = if (rtl) -angle else angle },
                )
                Spacer(Modifier.width(13.dp))
                Text(
                    title,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false),
                    style = AureaType.Base.merge(TextStyle(fontSize = 14.sp, fontWeight = FontWeight.W400, color = AureaColors.Text)),
                )
                Spacer(Modifier.width(8.dp))
                if (!section.open) {
                    Text(countText, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.FxTipText)))
                }
            }
            if (section.toggle != null) {
                AureaToggle(
                    checked = toggleOn,
                    enabled = toggleEnabled,
                    modifier = Modifier.testTag("effects.section.toggle.$effectId.${section.ordinal}").semantics {
                        contentDescription = toggleLabel
                        role = Role.Switch
                        toggleableState = if (toggleOn) ToggleableState.On else ToggleableState.Off
                    },
                    onCheckedChange = onToggle,
                )
                Spacer(Modifier.width(20.dp))
            }
        }
    }
}

/** DICA só de leitura: ⓘ 14 + texto 12 em «texto de dica», margens 8, acima da linha. testTag `effects.tip.<efeito>.<índice>`. */
@Composable
internal fun FxTipRow(effectId: Int, index: Int, text: String) {
    val a11y = stringResource(R.string.fxui_a11y_tip, text)
    Row(
        Modifier
            .fillMaxWidth()
            .padding(start = 8.dp, end = 8.dp, top = 6.dp, bottom = 2.dp)
            .testTag("effects.tip.$effectId.$index")
            .semantics(mergeDescendants = true) { contentDescription = a11y },
        verticalAlignment = Alignment.Top,
        horizontalArrangement = Arrangement.Start,
    ) {
        CupertinoIcon(CupertinoGlyph.InfoCircle, 14.dp, AureaColors.FxTipText, Modifier.padding(top = 1.dp))
        Spacer(Modifier.width(8.dp))
        Text(text, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.FxTipText)))
    }
}

/**
 * DESLIZAR PARA A ESQUERDA numa linha da lista de efeitos apaga o efeito
 * ([fxSwipeCommits]); antes do limite, solta e volta. Atrás da linha aparece a
 * faixa vermelha com 🗑 (Omega: na forma da linha de 37 dp, raio 5). O leitor de
 * tela ganha a mesma ação ("Remover …") sem o gesto.
 *
 * 0.3.6 (sidebar): o `draggable` horizontal tomava o dedo assim que o X passava
 * da folga, mesmo num arrasto quase vertical, e o deslocamento andava por
 * corrotinas soltas (`snapTo` a cada delta) que podiam cancelar a animação final
 * antes do `onDelete`. Agora é um gesto próprio: só toma o dedo se, ao passar da
 * folga, o movimento é mais horizontal que vertical ([fxSwipeIsHorizontal]) e
 * ninguém por dentro (≡ ou toque longo de reordenar) consumiu; vertical fica com a
 * rolagem da lista. O deslocamento é estado simples e a decisão sai no soltar.
 */
@Composable
internal fun FxSwipeToDelete(
    enabled: Boolean,
    removeLabel: String,
    onDelete: () -> Unit,
    modifier: Modifier = Modifier,
    shape: Shape = RoundedCornerShape(5.dp),
    content: @Composable () -> Unit,
) {
    val scope = rememberCoroutineScope()
    // Deslocamento LÓGICO (≤ 0 = para o início da linha); em RTL a tela espelha.
    var offset by remember { mutableFloatStateOf(0f) }
    val settle = remember { arrayOfNulls<Job>(1) }
    var width by remember { mutableFloatStateOf(0f) }
    val minPx = with(LocalDensity.current) { 96.dp.toPx() }
    val rtl = LocalLayoutDirection.current == LayoutDirection.Rtl
    val hint = stringResource(R.string.fxui_a11y_swipe_delete)
    val active by rememberUpdatedState(enabled)
    val delete by rememberUpdatedState(onDelete)
    Box(
        modifier
            .onSizeChanged { width = it.width.toFloat() }
            .semantics {
                customActions = listOf(CustomAccessibilityAction(removeLabel) { onDelete(); true })
                stateDescription = hint
            },
    ) {
        if (offset < 0f) {
            Row(
                Modifier.matchParentSize().clip(shape).background(AureaColors.Danger),
                horizontalArrangement = Arrangement.End,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                CupertinoIcon(CupertinoGlyph.Trash, 18.dp, AureaColors.Text, Modifier.padding(end = 14.dp))
            }
        }
        Box(
            Modifier
                .graphicsLayer { translationX = if (rtl) -offset else offset }
                .pointerInput(rtl) {
                    awaitEachGesture {
                        // Passe Main: os filhos (≡, toque longo, olho) veem antes.
                        val down = awaitFirstDown(requireUnconsumed = false)
                        if (!active) return@awaitEachGesture
                        val slop = viewConfiguration.touchSlop
                        var total = Offset.Zero
                        var claimed = false
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!change.pressed) break
                            if (!claimed) {
                                // Um filho já tomou o dedo (reordenar): não é nosso.
                                if (change.isConsumed) return@awaitEachGesture
                                total += change.positionChange()
                                if (total.getDistance() < slop) continue
                                // Vertical: a rolagem da lista; nada consumido.
                                if (!fxSwipeIsHorizontal(total.x, total.y)) return@awaitEachGesture
                                claimed = true
                                settle[0]?.cancel()
                            }
                            val dx = change.positionChange().x
                            change.consume()
                            offset = (offset + if (rtl) -dx else dx).coerceIn(-width, 0f)
                        }
                        if (claimed) {
                            val commit = active && fxSwipeCommits(offset, width, minPx)
                            settle[0] = scope.launch {
                                if (commit) {
                                    animate(offset, -width, animationSpec = tween(160)) { v, _ -> offset = v }
                                    delete()
                                    offset = 0f
                                } else {
                                    animate(offset, 0f, animationSpec = tween(200)) { v, _ -> offset = v }
                                }
                            }
                        }
                    }
                },
        ) { content() }
    }
}
