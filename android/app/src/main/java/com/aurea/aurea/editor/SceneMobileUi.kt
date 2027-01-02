package com.aurea.aurea.editor

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.drawText
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_MOVE
import com.aurea.aurea.state.GIZMO_ROTATE
import com.aurea.aurea.state.GIZMO_SCALE
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaMin
import com.aurea.aurea.ui.ds.AureaSurfaceTone
import com.aurea.aurea.ui.ds.KeypadRequest
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.ds.MinDot
import com.aurea.aurea.ui.ds.MinRuler
import com.aurea.aurea.ui.ds.NumericKeypadSheet
import com.aurea.aurea.ui.ds.comUnidade
import com.aurea.aurea.ui.ds.minText
import com.aurea.aurea.ui.ds.numeroPtBr
import com.aurea.aurea.ui.i18n.KeepLtr
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin

// =============================================================================
// CENA 3D NO CELULAR (01/01/2027, desenho aprovado pelo dono). A mesma ordem da tela de
// composição: nome do objeto em cima, prévia, play, timeline e UM painel embaixo. Nada de
// caixa: o escolhido é texto claro com a bolinha da marca. Par do iOS: SceneMobileUi.swift.
// =============================================================================

internal object SceneDims {
    val Header = 54.dp
    val Transport = 48.dp
    val Tabs = 46.dp
    val Axis = 42.dp
    val Tools = 62.dp
    val AddHead = 62.dp
    val Lane = 36.dp
    val Ruler = 24.dp
}

/** Alto da folha de baixo: dois cantos bem redondos, sem contorno. */
internal val ScenePanelShape = RoundedCornerShape(topStart = 24.dp, topEnd = 24.dp)

/** A folha dos botões cheios da cena (o mesmo recorte do play). */
private val SceneLeaf = RoundedCornerShape(topStart = 18.dp, topEnd = 6.dp, bottomEnd = 18.dp, bottomStart = 6.dp)

/** Um ícone solto: sem caixa; ligado, fica na cor da marca. */
@Composable
internal fun SceneMobileIcon(glyph: Char, label: String, tag: String, selected: Boolean = false, enabled: Boolean = true,
                             size: Dp = 21.dp, modifier: Modifier = Modifier.size(46.dp), onClick: () -> Unit) {
    Box(modifier.testTag(tag)
        .semantics {
            contentDescription = label
            role = Role.Button
            if (selected) this.selected = true
        }
        .tocavel(enabled = enabled, haptic = true, onClick = onClick), contentAlignment = Alignment.Center) {
        CupertinoIcon(glyph, size, when {
            !enabled -> AureaColors.Disabled
            selected -> AureaSkin.brand
            else -> AureaColors.Text
        })
    }
}

// --- Cabeçalho ---------------------------------------------------------------------

/** ‹ | o objeto escolhido (abre a lista da cena) | ⋯. */
@Composable
internal fun SceneMobileHeader(store: EditorStore, selected: LayerRow?, height: Dp, listOpen: Boolean,
                               onList: () -> Unit, entries: List<MenuEntry>) {
    val scene = stringResource(R.string.scene_workspace)
    val objects = stringResource(R.string.scene_objects)
    val hasObjects = store.layers.any { it.isThreeD }
    val name = selected?.name?.takeIf { it.isNotBlank() }
    Row(Modifier.fillMaxWidth().height(height).padding(horizontal = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        SceneMobileIcon(CupertinoGlyph.ChevronLeft, stringResource(R.string.editor_voltar_editor), "scene.home", onClick = store::exitSceneEditor)
        Box(Modifier.weight(1f).fillMaxHeight().testTag("scene.header.title"), contentAlignment = Alignment.CenterStart) {
            Column(Modifier.fillMaxHeight().testTag("scene.hierarchy")
                .semantics(mergeDescendants = true) {
                    contentDescription = if (name != null) "$name. $objects" else objects
                    role = Role.Button
                    this.selected = listOpen
                }
                .tocavel(enabled = hasObjects, haptic = true, onClick = onList).padding(horizontal = 4.dp),
                verticalArrangement = Arrangement.Center) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(name ?: scene, color = AureaColors.Text, fontSize = 16.sp, fontWeight = FontWeight.W700, maxLines = 1,
                        overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
                    if (hasObjects) {
                        Spacer(Modifier.width(6.dp))
                        CupertinoIcon(if (listOpen) CupertinoGlyph.ChevronUp else CupertinoGlyph.ChevronDown, 11.dp, AureaColors.Muted)
                    }
                }
                if (name != null) Text(scene, color = AureaColors.Muted, fontSize = 11.5.sp, maxLines = 1)
            }
        }
        var open by remember { mutableStateOf(false) }
        Box {
            SceneMobileIcon(CupertinoGlyph.Ellipsis, stringResource(R.string.s3d_more), "scene.header.more") { open = true }
            AnchoredMenu(open, { open = false }, entries, width = 276.dp, tone = AureaSurfaceTone.Editor, alignEnd = true, tag = "scene.header.more.list")
        }
    }
}

// --- Em cima da prévia ---------------------------------------------------------------

/** "Livre · Câmera", soltos sobre a cena. */
@Composable
internal fun SceneViewTabs(store: EditorStore, modifier: Modifier) {
    val camera = store.sceneCameraView
    Row(modifier.selectableGroup()) {
        SceneWord(stringResource(R.string.scene_view_free), !camera, "scene.viewport.free", shadow = true) { if (camera) store.toggleSceneCameraView() }
        SceneWord(stringResource(R.string.scene_view_camera), camera, "scene.viewport.camera", shadow = true,
            enabled = store.sculpt?.spatialCamera != true) { if (!camera) store.toggleSceneCameraView() }
    }
}

/** Uma palavra que escolhe: clara com a bolinha embaixo quando é a da vez. */
@Composable
private fun SceneWord(label: String, on: Boolean, tag: String, shadow: Boolean = false, enabled: Boolean = true, size: Float = 14f,
                      hint: String? = null, onClick: () -> Unit) {
    Column(Modifier.height(SceneDims.Tabs).widthIn(min = 48.dp).testTag(tag).alpha(if (enabled) 1f else 0.4f)
        .semantics(mergeDescendants = true) {
            selected = on
            role = Role.Tab
            hint?.let { stateDescription = it }
        }
        .tocavel(enabled = enabled, shrink = 0.96f, haptic = true, onClick = onClick).padding(horizontal = 11.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
        Spacer(Modifier.height(8.dp))
        // Sobre a cena a palavra apagada continua branca: o cinza some num fundo claro.
        val ink = minText(on, size).let { if (!shadow) it else it.copy(color = Color.White.copy(alpha = if (on) 1f else .72f), shadow = Shadow(Color.Black.copy(alpha = .8f), Offset.Zero, 6f)) }
        Text(label, maxLines = 1, style = ink)
        Spacer(Modifier.height(3.dp))
        MinDot(on)
    }
}

/**
 * Os eixos do mundo na tela: (direção, profundidade) de X, Y e Z pela base da câmera de
 * órbita do motor (Renderer.cpp). Y do AUREA desce. Par: `SceneCompass.axes` (Swift).
 */
internal fun sceneCompassAxes(yawDegrees: Float, pitchDegrees: Float): List<Pair<Offset, Float>> {
    val yaw = Math.toRadians(yawDegrees.toDouble()); val pitch = Math.toRadians(pitchDegrees.toDouble())
    val zx = (-sin(yaw) * cos(pitch)).toFloat(); val zy = sin(pitch).toFloat(); val zz = (cos(yaw) * cos(pitch)).toFloat()
    val flat = hypot(zz, zx).coerceAtLeast(1e-5f)
    val xx = zz / flat; val xz = -zx / flat
    return listOf(
        Offset(xx, zy * xz) to zx,
        Offset(0f, zz * xx - zx * xz) to zy,
        Offset(xz, -zy * xx) to zz,
    )
}

/** A bússola: três fios brancos com a letra na ponta. O toque abre as vistas prontas. */
@Composable
internal fun SceneCompass(store: EditorStore, entries: List<MenuEntry>, modifier: Modifier) {
    var open by remember { mutableStateOf(false) }
    val label = stringResource(R.string.scene_views)
    val measurer = rememberTextMeasurer()
    Box(modifier) {
        KeepLtr {
            Canvas(Modifier.size(58.dp).testTag("scene.viewport.views").semantics { contentDescription = label; role = Role.Button }
                .tocavel(haptic = true) { open = true }) {
                val center = Offset(size.width / 2f, size.height / 2f)
                val reach = 15.dp.toPx()
                val shade = Color.Black.copy(alpha = .28f)
                sceneCompassAxes(store.sceneYaw, store.scenePitch).withIndex().sortedByDescending { it.value.second }.forEach { (axis, value) ->
                    val (dir, depth) = value
                    val ink = Color.White.copy(alpha = .95f - .3f * depth.coerceIn(0f, 1f))
                    val tip = center + dir * reach
                    drawLine(shade, center, tip, 3.4.dp.toPx(), StrokeCap.Round)
                    drawLine(ink, center, tip, 1.5.dp.toPx(), StrokeCap.Round)
                    val letter = measurer.measure("XYZ"[axis].toString(), TextStyle(color = ink, fontSize = 9.5.sp, fontWeight = FontWeight.W700,
                        shadow = Shadow(Color.Black.copy(alpha = .7f), Offset.Zero, 4f)))
                    val length = dir.getDistance()
                    // Um eixo apontado para quem olha não tem direção na tela: a letra sai do centro.
                    val away = if (length > .2f) dir / length else Offset(-.7f, .7f)
                    val at = tip + away * 7.5.dp.toPx()
                    drawText(letter, topLeft = Offset(at.x - letter.size.width / 2f, at.y - letter.size.height / 2f))
                }
            }
        }
        AnchoredMenu(open, { open = false }, entries, tone = AureaSurfaceTone.Editor, alignEnd = true, tag = "scene.viewport.views.list")
    }
}

// --- Transporte ------------------------------------------------------------------------

/** ↶ ↷ · play · ◆ · abrir a timeline. Aberta, entram os saltos entre keyframes dos dois lados do play. */
@Composable
internal fun SceneMobileTransport(store: EditorStore, expanded: Boolean, keyHere: Boolean, onKey: () -> Unit, onExpand: () -> Unit) = KeepLtr {
    val has = store.primary != null
    Row(Modifier.fillMaxWidth().height(SceneDims.Transport), verticalAlignment = Alignment.CenterVertically) {
        val cell = Modifier.weight(1f).fillMaxHeight()
        SceneMobileIcon(CupertinoGlyph.ArrowUturnLeft, stringResource(R.string.editor_desfazer), "scene.undo", enabled = store.project.canUndo, modifier = cell, onClick = store::undo)
        SceneMobileIcon(CupertinoGlyph.ArrowUturnRight, stringResource(R.string.editor_refazer), "scene.redo", enabled = store.project.canRedo, modifier = cell, onClick = store::redo)
        if (expanded) SceneMobileIcon(CupertinoGlyph.BackwardEnd, stringResource(R.string.s3d_prev_key), "scene.key.previous", enabled = has, modifier = cell) { store.stepToKeyframe(-1) }
        PlayButton(store, Modifier.weight(1f), tag = "scene.transport.play")
        if (expanded) SceneMobileIcon(CupertinoGlyph.ForwardEnd, stringResource(R.string.s3d_next_key), "scene.key.next", enabled = has, modifier = cell) { store.stepToKeyframe(1) }
        SceneMobileIcon(if (keyHere) CupertinoGlyph.SuitDiamondFill else CupertinoGlyph.SuitDiamond,
            stringResource(if (keyHere) R.string.panel_tirar_keyframe_daqui else R.string.panel_marcar_keyframe_aqui), "scene.key",
            selected = keyHere, enabled = has, modifier = cell, onClick = onKey)
        SceneMobileIcon(if (expanded) CupertinoGlyph.ChevronDown else CupertinoGlyph.ChevronUp,
            stringResource(if (expanded) R.string.s3d_mobile_collapse else R.string.panel_expandir), "scene.timeline.expand", size = 18.dp, modifier = cell, onClick = onExpand)
    }
}

// --- Painel de baixo ---------------------------------------------------------------------

/** Uma ferramenta da fileira: ícone solto e nome embaixo. [menu] = o que se ancora nela. */
internal class SceneTool(val glyph: Char, val label: String, val tag: String, val locked: Boolean = false,
                         val menu: (@Composable () -> Unit)? = null, val onClick: () -> Unit)

/** As ferramentas dividem a largura; passando de cinco, a fileira corre e a última aparece pela metade. */
@Composable
internal fun SceneToolRow(tools: List<SceneTool>, modifier: Modifier = Modifier) {
    BoxWithConstraints(modifier.fillMaxWidth().height(SceneDims.Tools)) {
        val cell = (if (tools.size <= 5) maxWidth / tools.size.coerceAtLeast(1) else maxWidth / 5.5f).coerceAtLeast(58.dp)
        Row(Modifier.fillMaxWidth().fillMaxHeight().horizontalScroll(rememberScrollState())) {
            tools.forEach { tool ->
                key(tool.tag) {
                    Box(Modifier.width(cell).fillMaxHeight()) {
                        Column(Modifier.fillMaxWidth().fillMaxHeight().testTag(tool.tag)
                            .semantics(mergeDescendants = true) { contentDescription = tool.label; role = Role.Button }
                            .tocavel(haptic = true, onClick = tool.onClick),
                            horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                            Box {
                                CupertinoIcon(tool.glyph, 24.dp, AureaColors.Text)
                                if (tool.locked) com.aurea.aurea.effects.HyperLockBadge(Modifier.align(Alignment.TopEnd).offset(x = 14.dp, y = (-6).dp))
                            }
                            Spacer(Modifier.height(5.dp))
                            Text(tool.label, color = AureaColors.Text, fontSize = 11.5.sp, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                textAlign = TextAlign.Center, modifier = Modifier.padding(horizontal = 3.dp))
                        }
                        tool.menu?.invoke()
                    }
                }
            }
        }
    }
}

/** Nada escolhido: o que dá para pôr na cena. */
@Composable
internal fun SceneAddPanel(tools: List<SceneTool>, wide: Boolean, onAdd: () -> Unit) {
    val title = stringResource(R.string.scene_add_title)
    val hint = stringResource(R.string.scene_add_hint)
    val head = @Composable { modifier: Modifier ->
        Row(modifier.height(SceneDims.AddHead).testTag("scene.add")
            .semantics(mergeDescendants = true) { contentDescription = "$title. $hint"; role = Role.Button }
            .tocavel(haptic = true, onClick = onAdd).padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
            Box(Modifier.size(46.dp).background(AureaSkin.play, SceneLeaf), contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.Plus, 24.dp, Color.White)
            }
            Spacer(Modifier.width(14.dp))
            Column {
                Text(title, color = AureaColors.Text, fontSize = 15.5.sp, fontWeight = FontWeight.W700, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(hint, color = AureaColors.Muted, fontSize = 12.5.sp, maxLines = 2, lineHeight = 15.sp, overflow = TextOverflow.Ellipsis)
            }
        }
    }
    if (wide) Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        head(Modifier.weight(1f)); SceneToolRow(tools, Modifier.weight(1.3f))
    } else Column(Modifier.fillMaxWidth().padding(top = 8.dp, bottom = 6.dp)) { head(Modifier.fillMaxWidth()); SceneToolRow(tools) }
}

/** O que uma aba do painel mexe: trilha do X, unidade, casas, passo da régua e limites. */
private class SceneAxisSpec(val property: Int, val unit: String, val decimals: Int, val perDp: Float, val limit: Float)

private fun sceneAxisSpec(tool: Int): SceneAxisSpec = when (tool) {
    GIZMO_ROTATE -> SceneAxisSpec(TrackProperty.ROTATION_X, "°", 0, .2f, 36000f)
    GIZMO_SCALE -> SceneAxisSpec(TrackProperty.SCALE_X, "", 2, .004f, 100f)
    else -> SceneAxisSpec(TrackProperty.POSITION_X, "", 0, .4f, 100000f)
}

/**
 * Objeto escolhido: Mover · Girar · Escala, os três eixos na régua do AUREA e as ferramentas.
 * Na pose do esqueleto as abas valem para o osso; com a timeline aberta os eixos dão lugar a ela.
 */
@Composable
internal fun SceneObjectPanel(store: EditorStore, selected: LayerRow, tools: List<SceneTool>, wide: Boolean, showAxes: Boolean,
                              onTool: (Int) -> Unit, onDeselect: () -> Unit) {
    val pose = rigPoseActive(store)
    val current = if (pose) (if (store.poseMove) GIZMO_MOVE else GIZMO_ROTATE) else store.gizmoTool
    val idle = store.sceneSelectOnly || (pose && store.poseIk)
    val tabs: @Composable RowScope.() -> Unit = {
        Row(Modifier.weight(1f).horizontalScroll(rememberScrollState()).selectableGroup()) {
            SceneWord(stringResource(R.string.gizmo_tool_move), !idle && current == GIZMO_MOVE, "scene.tool.move", size = 15f,
                hint = gizmoToolHint(store, GIZMO_MOVE)) { onTool(GIZMO_MOVE) }
            SceneWord(stringResource(R.string.gizmo_tool_rotate), !idle && current == GIZMO_ROTATE, "scene.tool.rotate", size = 15f,
                hint = gizmoToolHint(store, GIZMO_ROTATE)) { onTool(GIZMO_ROTATE) }
            if (!pose) SceneWord(stringResource(R.string.gizmo_tool_scale), !idle && current == GIZMO_SCALE, "scene.tool.scale", size = 15f,
                hint = gizmoToolHint(store, GIZMO_SCALE)) { onTool(GIZMO_SCALE) }
        }
    }
    val close = @Composable {
        SceneMobileIcon(CupertinoGlyph.Xmark, stringResource(R.string.scene_deselect), "scene.dock.back", size = 15.dp, onClick = onDeselect)
    }
    Column(Modifier.fillMaxWidth().padding(top = 2.dp, bottom = 6.dp)) {
        Row(Modifier.fillMaxWidth().padding(start = 6.dp, end = 2.dp), verticalAlignment = Alignment.CenterVertically) {
            tabs()
            if (wide) SceneToolRow(tools, Modifier.weight(1.4f))
            close()
        }
        if (showAxes && !pose) SceneAxes(store, selected, current, wide)
        if (!wide) SceneToolRow(tools)
    }
}

@Composable
private fun SceneAxes(store: EditorStore, selected: LayerRow, tool: Int, wide: Boolean) {
    val detail = store.detail?.takeIf { it.id == selected.id } ?: return
    val spec = sceneAxisSpec(tool)
    val values = when (tool) { GIZMO_ROTATE -> detail.rotation; GIZMO_SCALE -> detail.scale; else -> detail.position }
    val title = stringResource(when (tool) { GIZMO_ROTATE -> R.string.s3d_rotation; GIZMO_SCALE -> R.string.s3d_scale; else -> R.string.s3d_position })
    var keypad by remember(detail.id, tool) { mutableStateOf<KeypadRequest?>(null) }
    // A camada é a da hora em que o painel desenhou: trocar a seleção no meio não grava na outra.
    val line = @Composable { axis: Int, modifier: Modifier ->
        key(detail.id, tool, axis) {
            SceneAxis(store, detail.id, spec, "$title ${"XYZ"[axis]}", axis, values.getOrElse(axis) { 0f }, !selected.locked, modifier) { keypad = it }
        }
    }
    AureaMin {
        KeepLtr {
            if (wide) Row(Modifier.fillMaxWidth().testTag("scene.transform.panel")) { repeat(3) { line(it, Modifier.weight(1f)) } }
            else Column(Modifier.fillMaxWidth().testTag("scene.transform.panel")) { repeat(3) { line(it, Modifier.fillMaxWidth()) } }
        }
    }
    keypad?.let { NumericKeypadSheet(it) { keypad = null } }
}

@Composable
private fun SceneAxis(store: EditorStore, layer: Long, spec: SceneAxisSpec, title: String, axis: Int, value: Float, enabled: Boolean,
                      modifier: Modifier, onKeypad: (KeypadRequest) -> Unit) {
    val format = { v: Float -> comUnidade(numeroPtBr(v, spec.decimals), spec.unit) }
    val write = { v: Float -> store.setTransform(spec.property + axis, v, layer) }
    Row(modifier.height(SceneDims.Axis).padding(start = 18.dp, end = 8.dp).alpha(if (enabled) 1f else .45f), verticalAlignment = Alignment.CenterVertically) {
        Text("XYZ"[axis].toString(), color = AureaColors.Text, fontSize = 14.sp, fontWeight = FontWeight.W700, modifier = Modifier.width(22.dp))
        MinRuler(title, value, spec.perDp, -spec.limit, spec.limit, spec.decimals, format,
            onStart = { store.beginGesture(title) }, onValue = write, onEnd = { store.endGesture() },
            modifier = Modifier.weight(1f).height(32.dp), enabled = enabled)
        Box(Modifier.width(74.dp).fillMaxHeight().testTag("scene.transform.$axis")
            .semantics(mergeDescendants = true) { contentDescription = title; role = Role.Button }
            .tocavel(enabled = enabled) { onKeypad(KeypadRequest(title, value, spec.unit, -spec.limit, spec.limit, spec.decimals) { write(it) }) }
            .padding(end = 10.dp), contentAlignment = Alignment.CenterEnd) {
            Text(format(value), color = AureaColors.Text, fontSize = 15.sp, fontWeight = FontWeight.W600, maxLines = 1, style = minText(true, 15f))
        }
    }
}

/** A folha de baixo: cor do painel do tema; quando falta altura, o conteúdo corre. */
@Composable
internal fun SceneBottomSheet(maxHeight: Dp, content: @Composable () -> Unit) {
    Box(Modifier.fillMaxWidth().heightIn(max = maxHeight).clip(ScenePanelShape).background(AureaSkin.panel).testTag("scene.dock")) {
        Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState())) { content() }
    }
}
