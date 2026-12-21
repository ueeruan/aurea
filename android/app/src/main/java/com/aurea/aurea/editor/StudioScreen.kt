package com.aurea.aurea.editor

import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.zIndex
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontStyle
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.PanelBarActions
import com.aurea.aurea.editor.panels.PanelContent
import com.aurea.aurea.editor.panels.StudioCurveFrame
import com.aurea.aurea.editor.panels.panelSectionTitle
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaModalSheet
import com.aurea.aurea.ui.ds.AureaNamePrompt
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.i18n.KeepLtr
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
//  A EDIÇÃO (1.1.5) — a segunda interface, ao lado da Composição.
//  Estrutura em docs/architecture/STUDIO_UI_115.md.
//
//  O projeto é o mesmo da Composição: camadas livres, sem ímã. Sem camada escolhida o
//  rodapé tem as funções de adicionar; com camada, as ferramentas do tipo dela. A
//  tela só aciona o motor; painéis que o AUREA já tem entram na moldura daqui.
// =============================================================================

private val BarH = 50.dp
private val PanelBarH = 44.dp
private val PlayH = 40.dp
private val LevelsH = 40.dp
private val StripH = 78.dp
private val QuickH = 44.dp

/** Níveis de grupo que a Edição oferece (o principal + 5). */
private const val StudioMaxDepth = 5

private class StudioTool(val id: String, val icon: EditIcon, val label: Int, val action: () -> Unit)

/** O painel que cada ferramenta abre: no PC a fileira fica à vista e a do painel aberto acende. */
private val StudioToolPanels = mapOf(
    "transform" to EditorPanel.Transform, "fx" to EditorPanel.Effects, "preset" to EditorPanel.Presets, "blend" to EditorPanel.Appearance,
    "volume" to EditorPanel.Audio, "fade" to EditorPanel.Audio, "textMotion" to EditorPanel.Text, "speed" to EditorPanel.Speed,
    "filters" to EditorPanel.Filters, "adjust" to EditorPanel.Adjust, "lens" to EditorPanel.Camera, "mask" to EditorPanel.Mask,
    "live2d" to EditorPanel.Character,
)

@Composable
internal fun StudioEditor(store: EditorStore, ui: EditorUi, stage: @Composable (Modifier) -> Unit, wide: Boolean) {
    LaunchedEffect(Unit) { ViewModes.columnOpen = false }
    val picking = store.layerSelectMode
    LaunchedEffect(picking) { if (picking) ui.panel = null }
    // 18/12/2026: ler `store.layers` no corpo refazia a tela inteira a cada revisão;
    // derivados só avisam quando o que se usa daqui muda.
    val layer = remember(store) { derivedStateOf { store.layers.firstOrNull { it.id == store.primary } } }.value
    val noLayers by remember(store) { derivedStateOf { store.layers.isEmpty() } }
    val hasCamera by remember(store) { derivedStateOf { store.layers.any { it.kind == LayerType.Camera.kind } } }
    val actions = rememberStudioActions(store, ui)
    // Fica aqui para a rolagem das ferramentas sobreviver a abrir e fechar um painel.
    val tools = rememberLazyListState()
    LaunchedEffect(layer?.id) { tools.scrollToItem(0) }
    val panel = ui.panel.takeUnless { ui.fullscreen }
    val curve = panel == EditorPanel.Curve && !wide && !PlatformStudio.desktop
    val texting = store.textEditLayer != null && !ui.fullscreen
    BoxWithConstraints(Modifier.fillMaxSize().background(AureaColors.EditorCanvas).testTag("studio")) {
        val total = maxHeight
        val fontScale = LocalDensity.current.fontScale.coerceIn(1f, 2f)
        val footer = 86.dp + 24.dp * (fontScale - 1f)
        val topBar = if (panel != null) PanelBarH else BarH
        val panelH = (total * .42f).coerceIn(190.dp, 380.dp).coerceAtMost((total - topBar - PlayH - StripH - 96.dp).coerceAtLeast(0.dp))
        val timelineH = 256.dp.coerceAtMost((total * .36f).coerceAtLeast(132.dp))
        val preview: @Composable (Modifier) -> Unit = { modifier ->
            Box(modifier) {
                KeepLtr { stage(Modifier.fillMaxSize().testTag("studio.preview")) }
                if (noLayers && !ui.fullscreen) StudioAddMedia(Modifier.align(Alignment.Center), actions.media)
                if (!ui.fullscreen && panel == null && !texting && store.precompDepth == 0 && hasCamera)
                    StudioSceneView(Modifier.align(Alignment.BottomStart)) { if (store.playing) store.pause(); store.enterSceneEditor() }
            }
        }
        val timeline: @Composable (Modifier) -> Unit = { modifier ->
            Box(modifier) {
                val quick = layer.takeUnless { picking || PlatformStudio.desktop }
                KeepLtr { StudioTimeline(store, Modifier.fillMaxSize(), single = false, bottomInset = if (quick != null) 52f else 0f,
                    onMusic = actions.music.takeIf { store.precompDepth == 0 }) }
                if (quick != null) StudioQuickBar(store, quick, Modifier.align(Alignment.BottomCenter))
            }
        }
        val panelBody: @Composable (Modifier) -> Unit = { modifier ->
            Box(modifier.background(AureaColors.EditorPanel).testTag("studio.panel")) {
                if (panel != null) PanelContent(store, panel,
                    onClose = { if (panel == EditorPanel.Curve) closeCurvePanel(store, ui) else ui.panel = null },
                    onOpenPanel = { openPanel(store, ui, it) }, onOpenEffectsBrowser = { ui.effectsBrowser = true }, studio = true)
            }
        }
        val strip: @Composable () -> Unit = {
            KeepLtr { StudioTimeline(store, Modifier.fillMaxWidth().height(StripH), single = layer != null) }
        }
        val platform = PlatformStudio.layout
        if (platform != null) platform(store, ui, StudioSlots(
            layer = layer, panelOpen = panel != null || texting, texting = texting,
            topBar = { StudioProjectBar(store, ui) { if (layer != null && !picking && store.selection.size == 1) Box(Modifier.weight(1f)) { StudioLayerBar(store, layer) } else StudioTitle(store) } },
            textBar = { TextStyleBar(store) }, preview = preview, playBar = { StudioPlayBar(store, ui) },
            levels = { if (store.precompDepth > 0) StudioLevels(store) }, timeline = timeline,
            panelBar = { if (panel != null) StudioPanelBar(store, ui, panel, layer) },
            panel = { modifier -> if (texting) TextEditPanel(store, modifier) else panelBody(modifier) },
            tools = { modifier -> if (layer != null) StudioRail(store, ui, layer, actions, modifier) },
        )) else Column(Modifier.fillMaxSize()) {
            if (!ui.fullscreen) Box(Modifier.fillMaxWidth().height(if (texting) 52.dp else topBar).zIndex(if (texting) 2f else 0f)) {
                when {
                    texting -> TextStyleBar(store)
                    panel != null -> StudioPanelBar(store, ui, panel, layer)
                    layer != null && !picking -> StudioLayerBar(store, layer)
                    else -> StudioProjectBar(store, ui)
                }
            }
            if (wide) {
                Row(Modifier.fillMaxWidth().weight(1f)) {
                    Column(Modifier.weight(1f).fillMaxHeight()) {
                        preview(Modifier.fillMaxWidth().weight(1f))
                        StudioPlayBar(store, ui)
                    }
                    Column(Modifier.weight(1f).fillMaxHeight()) {
                        if (texting) TextEditPanel(store, Modifier.fillMaxWidth().weight(1f))
                        else if (panel != null) {
                            strip()
                            panelBody(Modifier.fillMaxWidth().weight(1f))
                        } else {
                            if (store.precompDepth > 0) StudioLevels(store)
                            timeline(Modifier.fillMaxWidth().weight(1f))
                            StudioFooter(store, layer, actions, tools, footer)
                        }
                    }
                }
            } else {
                // A superfície do motor fica sempre nesta posição; só a altura dela muda.
                preview(Modifier.fillMaxWidth().weight(1f))
                if (texting) TextEditPanel(store, Modifier.fillMaxWidth().weight(1f))
                else {
                    StudioPlayBar(store, ui)
                    if (!ui.fullscreen) {
                        if (panel != null) {
                            strip()
                            if (curve) Spacer(Modifier.height(panelH)) else panelBody(Modifier.fillMaxWidth().height(panelH))
                        } else {
                            if (store.precompDepth > 0) StudioLevels(store)
                            timeline(Modifier.fillMaxWidth().height(timelineH))
                            StudioFooter(store, layer, actions, tools, footer)
                        }
                    }
                }
            }
        }
        if (curve) Column(Modifier.fillMaxSize()) {
            Spacer(Modifier.height(topBar))
            Box(Modifier.fillMaxWidth().weight(1f)) {
                PanelContent(store, EditorPanel.Curve, onClose = { closeCurvePanel(store, ui) }, onOpenPanel = { openPanel(store, ui, it) },
                    onOpenEffectsBrowser = { ui.effectsBrowser = true }, studio = true,
                    studioCurve = StudioCurveFrame(total - topBar - PlayH - StripH - panelH, PlayH + StripH))
            }
        }
    }
    if (FontBrowserRequest.open) FontBrowserDialog(store, onPick = { font ->
        store.applyFontAnywhere(font)
        FontPrefs.recordUse(font)
        FontBrowserRequest.open = false
    }, onDismiss = { FontBrowserRequest.open = false })
    if (actions.sheet != null) StudioChoiceSheet(store, ui, actions)
    if (actions.transitions) TransitionLibraryDialog(store, onDismiss = { actions.transitions = false }, onApply = { actions.transitions = false })
}

// -----------------------------------------------------------------------------
// As barras de cima
// -----------------------------------------------------------------------------

@Composable
private fun BarIcon(
    icon: EditIcon, label: String, tag: String, enabled: Boolean = true, active: Boolean = false, width: Dp = 44.dp,
    onLongClick: (() -> Unit)? = null, onClick: () -> Unit,
) {
    StudioTip(tag, label) {
        Box(
            Modifier.size(width, 44.dp).testTag(tag).semantics { contentDescription = label; role = Role.Button; if (active) selected = true }
                .tocavel(enabled = enabled, shrink = .9f, onLongClick = onLongClick, onClick = onClick),
            contentAlignment = Alignment.Center,
        ) { EditToolIcon(icon, if (!enabled) AureaColors.Disabled else if (active) AureaColors.Accent else AureaColors.Text, 21.dp) }
    }
}

@Composable
private fun StudioProjectBar(store: EditorStore, ui: EditorUi, middle: @Composable RowScope.() -> Unit = { Spacer(Modifier.weight(1f)) }) {
    var menu by remember { mutableStateOf(false) }
    val project = store.project
    val short = minOf(project.width, project.height)
    val settings = stringResource(R.string.editor_ajustes_projeto)
    val view = stringResource(R.string.fxl_view)
    val toComposition = stringResource(R.string.studio_to_composition)
    val autokey = stringResource(if (store.autoKeyTransforms) R.string.i18n_autokey_on else R.string.i18n_autokey_off)
    val aeProject = stringResource(R.string.ae_project_import)
    val ae = stringResource(R.string.ae_import_menu)
    val captions = stringResource(R.string.edit_dock_captions)
    val voice = stringResource(R.string.edit_audio_voice)
    val plugins = com.aurea.aurea.effects.pluginEditorMenuEntries(store)
    Row(Modifier.fillMaxWidth().height(BarH).background(AureaColors.EditorTopBar).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        BoxedIcon(EditIcon.Close, stringResource(R.string.common_close), "studio.close") { store.closeProject() }
        middle()
        Box {
            BoxedIcon(EditIcon.More, stringResource(R.string.edit_more), "studio.more") { menu = true }
            AnchoredMenu(menu, { menu = false }, buildList {
                add(MenuEntry.Item(toComposition, tag = "studio.toComposition") { store.setUiMode(UI_MODE_COMPOSITION) })
                add(MenuEntry.Item(settings, tag = "studio.settings") { openSheet(store, ui, ShellSheet.ProjectSettings) })
                add(MenuEntry.Divider)
                add(MenuEntry.Item(view, checked = ViewModes.columnOpen) { ViewModes.columnOpen = !ViewModes.columnOpen })
                add(MenuEntry.Item(autokey) { store.autoKeyTransforms = !store.autoKeyTransforms })
                add(MenuEntry.Item(captions) { openPanel(store, ui, EditorPanel.Captions) })
                add(MenuEntry.Item(voice) { if (store.playing) store.pause(); ui.voice = true })
                add(MenuEntry.Item(aeProject) { store.requestAeProjectImport() })
                add(MenuEntry.Item(ae) { store.requestAeImport() })
                addAll(plugins)
            }, alignEnd = true, tag = "studio.menu")
        }
        Row(
            Modifier.padding(horizontal = 4.dp).height(38.dp).clip(BoxShape).background(AureaColors.EditorRowPill).testTag("studio.resolution")
                .semantics(mergeDescendants = true) { role = Role.Button; contentDescription = "${short}p $settings" }
                .tocavel(shrink = .96f) { openSheet(store, ui, ShellSheet.ProjectSettings) }.padding(horizontal = 11.dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(5.dp),
        ) {
            Text("${short}p", style = AureaType.of(12.5f, FontWeight.W700).copy(fontStyle = FontStyle.Italic), maxLines = 1)
            EditToolIcon(EditIcon.ChevronDown, AureaColors.Text, 10.dp)
        }
        // 20/12 AureaEdita: o estilo do Model Edit nos clipes e batidas da cena (folha no EditorScreen).
        val aureaEdita = stringResource(R.string.aureaedita_title)
        StudioTip("studio.aureaEdita", aureaEdita) {
            Box(Modifier.size(44.dp).testTag("studio.aureaEdita").semantics { contentDescription = aureaEdita; role = Role.Button }
                .tocavel(shrink = .92f) { store.modelEdit.openSheet() }, contentAlignment = Alignment.Center) {
                Box(Modifier.size(38.dp).clip(BoxShape).background(AureaColors.EditorRowPill), contentAlignment = Alignment.Center) {
                    com.aurea.aurea.ui.theme.CupertinoIcon(com.aurea.aurea.ui.theme.CupertinoGlyph.WandStars, 19.dp, AureaColors.Accent)
                }
            }
        }
        BoxedIcon(EditIcon.Save, stringResource(R.string.edit_export), "studio.export", AureaColors.Accent, AureaColors.OnAccent) {
            if (store.playing) store.pause()
            ui.exporting = true
        }
    }
}

/** O nome do projeto no meio da barra (só no arranjo de computador). */
@Composable
private fun RowScope.StudioTitle(store: EditorStore) = Text(store.project.title, style = AureaType.of(14f, FontWeight.W600), maxLines = 1,
    overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(horizontal = 12.dp))

private val BoxShape = RoundedCornerShape(10.dp)

/** Os botões da barra do projeto: ícone numa caixa arredondada. */
@Composable
private fun BoxedIcon(icon: EditIcon, label: String, tag: String, fill: Color = AureaColors.EditorRowPill, tint: Color = AureaColors.Text, onClick: () -> Unit) {
    StudioTip(tag, label) {
        Box(Modifier.size(44.dp).testTag(tag).semantics { contentDescription = label; role = Role.Button }.tocavel(shrink = .92f, onClick = onClick), contentAlignment = Alignment.Center) {
            Box(Modifier.size(38.dp).clip(BoxShape).background(fill), contentAlignment = Alignment.Center) { EditToolIcon(icon, tint, 20.dp) }
        }
    }
}

@Composable
private fun StudioLayerBar(store: EditorStore, layer: LayerRow) {
    var renaming by remember(layer.id) { mutableStateOf(false) }
    var linking by remember(layer.id) { mutableStateOf(false) }
    val rename = stringResource(R.string.common_rename)
    Row(Modifier.fillMaxWidth().height(BarH).background(AureaColors.EditorTopBar).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        BarIcon(EditIcon.Back, stringResource(R.string.edit_back), "studio.layer.back") { store.clearSelection() }
        Text(layer.name.ifEmpty { stringResource(R.string.edt_unnamed_layer) }, style = AureaType.of(14f, FontWeight.W600), maxLines = 1, overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).testTag("studio.layer.name").semantics { stateDescription = rename }
                .tocavel(enabled = !layer.locked, shrink = 1f) { renaming = true }.padding(horizontal = 6.dp, vertical = 12.dp))
        if (layer.kind != LayerType.Audio.kind) {
            Box {
                BarIcon(EditIcon.Link, stringResource(R.string.studio_parent), "studio.layer.parent", !layer.locked, layer.hasParent) {
                    if (store.playing) store.pause()
                    linking = true
                }
                if (linking) LinkMenu(store, listOf(layer.id)) { linking = false }
            }
            StudioBlurButton(store, "studio.layer.blur")
            StudioThreeD(store, layer)
        }
    }
    if (renaming) AureaNamePrompt(rename, layer.name, { store.renameLayer(layer.id, it); renaming = false }) { renaming = false }
}

/** 3D da camada; câmera, luz e objeto 3D já são 3D e não desligam. */
@Composable
private fun StudioThreeD(store: EditorStore, layer: LayerRow) {
    val intrinsic = layer.kind in 8..10
    val on = layer.isThreeD || intrinsic
    val label = stringResource(R.string.studio_threed)
    Box(
        Modifier.size(44.dp).testTag("studio.layer.3d").semantics { contentDescription = label; selected = on }
            .tocavel(enabled = !layer.locked && !intrinsic, role = Role.Switch) { store.changeLayer3D(!on) },
        contentAlignment = Alignment.Center,
    ) {
        val color = if (on) AureaColors.Accent else AureaColors.Text
        Text("3D", style = AureaType.of(11f, FontWeight.W700, color = color),
            modifier = Modifier.border(1.5.dp, color, RoundedCornerShape(5.dp)).padding(horizontal = 5.dp, vertical = 3.dp))
    }
}

@Composable
private fun StudioPanelBar(store: EditorStore, ui: EditorUi, panel: EditorPanel, layer: LayerRow?) {
    Row(Modifier.fillMaxWidth().height(PanelBarH).background(AureaColors.EditorTopBar).padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
        BarIcon(EditIcon.Back, stringResource(R.string.edit_back), "studio.panel.back") { shellBack(store, ui) }
        Text(panelSectionTitle(store, panel), style = AureaType.of(14f, FontWeight.W600), maxLines = 1, overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).padding(horizontal = 6.dp).semantics { heading() })
        if (layer != null && panel == EditorPanel.Transform) StudioThreeD(store, layer)
        PanelBarActions.trailing?.invoke(this)
        PanelBarActions.more?.let { entries ->
            var menu by remember { mutableStateOf(false) }
            Box {
                BarIcon(EditIcon.More, stringResource(R.string.s3d_more), "studio.panel.more") { menu = true }
                AnchoredMenu(menu, { menu = false }, entries)
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Reprodução, níveis e edição rápida
// -----------------------------------------------------------------------------

@Composable
private fun StudioPlayBar(store: EditorStore, ui: EditorUi) {
    var quality by remember { mutableStateOf(false) }
    val scale = store.preview.scaleLabel
    val full = stringResource(R.string.i18n_preview_full)
    val qualityLabel = stringResource(R.string.studio_quality)
    val marked by remember { derivedStateOf { store.markers.frames.contains(store.playhead) } }
    KeepLtr {
        Box(Modifier.fillMaxWidth().height(PlayH).background(AureaColors.EditorBar).padding(horizontal = 4.dp)) {
            Row(Modifier.align(Alignment.CenterStart), verticalAlignment = Alignment.CenterVertically) {
                BarIcon(EditIcon.Undo, stringResource(R.string.common_undo), "studio.undo", store.project.canUndo, width = 38.dp) { store.undo() }
                BarIcon(EditIcon.Redo, stringResource(R.string.common_redo), "studio.redo", store.project.canRedo, width = 38.dp) { store.redo() }
                Box {
                    Box(Modifier.size(44.dp, 40.dp).testTag("studio.quality").semantics { contentDescription = qualityLabel; stateDescription = scale }
                        .tocavel { quality = true }, contentAlignment = Alignment.Center) {
                        Text(if (scale == "FULL") full else if (scale == "AUTO") "Auto" else scale, style = AureaType.of(10.5f, FontWeight.W700).copy(fontStyle = FontStyle.Italic), maxLines = 1,
                            modifier = Modifier.border(1.5.dp, AureaColors.Text, RoundedCornerShape(5.dp)).padding(horizontal = 4.dp, vertical = 1.dp))
                    }
                    AnchoredMenu(quality, { quality = false }, listOf(
                        MenuEntry.Header(qualityLabel),
                        MenuEntry.Item("Auto", selected = scale == "AUTO") { store.setPreviewScale(true) },
                        MenuEntry.Item(full, selected = scale == "FULL") { store.setPreviewScale(false, 1, 1) },
                        MenuEntry.Item("1/2", selected = scale == "1/2") { store.setPreviewScale(false, 1, 2) },
                        MenuEntry.Item("1/4", selected = scale == "1/4") { store.setPreviewScale(false, 1, 4) },
                        MenuEntry.Item("1/8", selected = scale == "1/8") { store.setPreviewScale(false, 1, 8) },
                    ), width = 180.dp)
                }
            }
            Row(Modifier.align(Alignment.Center), verticalAlignment = Alignment.CenterVertically) {
                BarIcon(EditIcon.FramePrev, stringResource(R.string.studio_prev_frame), "studio.prev", width = 38.dp) { if (store.playing) store.pause(); store.step(-1) }
                BarIcon(if (store.playing) EditIcon.Pause else EditIcon.Play,
                    stringResource(if (store.playing) R.string.editor_pausar else R.string.editor_reproduzir), "studio.play") { store.togglePlayback() }
                BarIcon(EditIcon.FrameNext, stringResource(R.string.studio_next_frame), "studio.next", width = 38.dp) { if (store.playing) store.pause(); store.step(1) }
            }
            Row(Modifier.align(Alignment.CenterEnd), verticalAlignment = Alignment.CenterVertically) {
                BarIcon(EditIcon.GroupLayers, stringResource(R.string.studio_multi), "studio.multi", active = store.layerSelectMode, width = 38.dp) {
                    val on = !store.layerSelectMode
                    ui.panel = null
                    if (!on) store.clearSelection()
                    store.changeLayerSelectMode(on)
                }
                BarIcon(EditIcon.Grid, stringResource(R.string.studio_grid), "studio.grid", active = ViewModes.grid, width = 38.dp) { ViewModes.grid = !ViewModes.grid }
                BarIcon(EditIcon.Marker, stringResource(R.string.studio_marker), "studio.marker", active = marked, width = 38.dp,
                    onLongClick = { store.editMarkerAtPlayhead() }) { store.toggleMarker() }
            }
        }
    }
}

/** Principal · Nível 1 · Nível 2…: tocar num nível sai dos grupos até ele. */
@Composable
private fun StudioLevels(store: EditorStore) {
    val depth = store.precompDepth
    LazyRow(
        Modifier.fillMaxWidth().height(LevelsH).background(AureaColors.EditorCanvas).testTag("studio.levels"),
        contentPadding = PaddingValues(horizontal = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        items(depth + 1) { level ->
            val here = level == depth
            Box(Modifier.height(40.dp).testTag("studio.level.$level").semantics { selected = here }
                .tocavel(enabled = !here) { repeat(depth - level) { store.closePrecomp() } }, contentAlignment = Alignment.Center) {
                Text(if (level == 0) stringResource(R.string.studio_level_main) else stringResource(R.string.studio_level, level),
                    style = AureaType.of(12f, FontWeight.W600, color = if (here) AureaColors.Accent else AureaColors.Text), maxLines = 1,
                    modifier = Modifier.clip(RoundedCornerShape(8.dp)).background(if (here) AureaColors.AccentDim else AureaColors.EditorRowPill)
                        .padding(horizontal = 12.dp, vertical = 6.dp))
            }
        }
    }
}

/** Subir/descer · cortar início, dividir, cortar fim (ou trazer/esticar até o cabeçote) · duplicar/excluir. */
@Composable
private fun StudioQuickBar(store: EditorStore, layer: LayerRow, modifier: Modifier) {
    val inside by remember(layer.id, layer.startFrame, layer.endFrame) {
        derivedStateOf { store.playhead >= layer.startFrame && store.playhead < layer.endFrame }
    }
    val free = !layer.locked
    fun report(ok: Boolean) { if (!ok) store.toastText(R.string.timeline_cut_failed) }
    fun cut(start: Boolean) {
        val live = store.playing
        if (live) store.pause()
        report(store.trimToPlayhead(layer.id, start, live))
    }
    KeepLtr {
        Row(
            modifier.padding(bottom = 4.dp).height(QuickH).clip(RoundedCornerShape(12.dp)).background(AureaColors.EditorPanel)
                .border(1.dp, AureaColors.EditorBarLine, RoundedCornerShape(12.dp)).padding(horizontal = 4.dp).testTag("studio.quick"),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            BarIcon(EditIcon.MoveUp, stringResource(R.string.studio_up), "studio.quick.up", free, width = 40.dp) { PlatformStudio.shift?.invoke(store, true) ?: studioShift(store, layer.id, up = true) }
            BarIcon(EditIcon.MoveDown, stringResource(R.string.studio_down), "studio.quick.down", free, width = 40.dp) { PlatformStudio.shift?.invoke(store, false) ?: studioShift(store, layer.id, up = false) }
            QuickDivider()
            if (inside) {
                BarIcon(EditIcon.CutHead, stringResource(R.string.studio_cut_start), "studio.quick.cutStart", free, width = 40.dp) { cut(true) }
                BarIcon(EditIcon.SplitHere, stringResource(R.string.edit_clip_split), "studio.quick.split", free, width = 40.dp) { store.splitAtPlayhead(listOf(layer.id)) }
                BarIcon(EditIcon.CutTail, stringResource(R.string.studio_cut_end), "studio.quick.cutEnd", free, width = 40.dp) { cut(false) }
            } else {
                BarIcon(EditIcon.MoveHere, stringResource(R.string.studio_move_here), "studio.quick.moveHere", free, width = 60.dp) {
                    if (store.playing) store.pause()
                    studioMoveTo(store, layer, store.playhead)
                }
                BarIcon(EditIcon.StretchHere, stringResource(R.string.studio_stretch_here), "studio.quick.stretchHere", free, width = 60.dp) {
                    if (store.playing) store.pause()
                    val at = store.playhead
                    report(if (at < layer.startFrame) store.trimStart(layer.id, at) else store.trimEnd(layer.id, at + 1))
                }
            }
            QuickDivider()
            BarIcon(EditIcon.Duplicate, stringResource(R.string.edit_clip_duplicate), "studio.quick.duplicate", width = 40.dp) { store.duplicateLayers(listOf(layer.id)) }
            BarIcon(EditIcon.Delete, stringResource(R.string.edit_clip_delete), "studio.quick.delete", free, width = 40.dp) { store.deleteLayers(listOf(layer.id)) }
        }
    }
}

@Composable
private fun QuickDivider() = Box(Modifier.padding(horizontal = 4.dp).size(1.dp, 20.dp).background(AureaColors.EditorBarLine))

// -----------------------------------------------------------------------------
// O rodapé: adicionar, ferramentas da camada ou a seleção múltipla
// -----------------------------------------------------------------------------

@Composable
private fun StudioAddMedia(modifier: Modifier, onClick: () -> Unit) {
    Column(
        modifier.testTag("studio.addMedia").semantics(mergeDescendants = true) { role = Role.Button }.tocavel(onClick = onClick).padding(20.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.size(52.dp).clip(RoundedCornerShape(14.dp)).background(AureaColors.AccentDim), contentAlignment = Alignment.Center) {
            EditToolIcon(EditIcon.Plus, AureaColors.Accent, 24.dp)
        }
        Spacer(Modifier.height(8.dp))
        Text(stringResource(R.string.studio_add_media), style = AureaType.of(13f, FontWeight.W600))
    }
}

/** Com uma câmera no projeto: abre a cena 3D vista por fora da câmera. */
@Composable
private fun StudioSceneView(modifier: Modifier, onClick: () -> Unit) {
    Row(
        modifier.padding(10.dp).height(38.dp).clip(RoundedCornerShape(19.dp)).background(AureaColors.EditorRowPill).testTag("studio.sceneView")
            .semantics(mergeDescendants = true) { role = Role.Button }.tocavel(shrink = .95f, onClick = onClick).padding(horizontal = 12.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(7.dp),
    ) {
        EditToolIcon(EditIcon.Cube, AureaColors.Text, 18.dp)
        Text(stringResource(R.string.studio_scene_view), style = AureaType.of(13f, FontWeight.W700), maxLines = 1)
    }
}

@Composable
private fun StudioFooter(store: EditorStore, layer: LayerRow?, actions: StudioActions, scroll: LazyListState, height: Dp) {
    if (store.layerSelectMode) {
        val count = store.selection.size
        Row(Modifier.fillMaxWidth().height(height).background(AureaColors.EditorBar).padding(horizontal = 8.dp).testTag("studio.picking"),
            verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.studio_selected, count), style = AureaType.of(13f, FontWeight.W600), modifier = Modifier.weight(1f).padding(start = 6.dp))
            if (store.precompDepth < StudioMaxDepth) ToolButton(StudioTool("group", EditIcon.GroupLayers, R.string.studio_group) {
                store.changeLayerSelectMode(false)
                store.precompose()
            }, count > 0)
            ToolButton(StudioTool("duplicate", EditIcon.Duplicate, R.string.edit_clip_duplicate) { store.duplicateLayers(); store.changeLayerSelectMode(false) }, count > 0)
            ToolButton(StudioTool("delete", EditIcon.Delete, R.string.edit_clip_delete) { store.deleteLayers(); store.changeLayerSelectMode(false) }, count > 0)
            BarIcon(EditIcon.Close, stringResource(R.string.common_cancel), "studio.picking.cancel") { store.clearSelection(); store.changeLayerSelectMode(false) }
        }
        return
    }
    val tools = if (layer == null) actions.add() else actions.tools(layer)
    LazyRow(Modifier.fillMaxWidth().height(height).background(AureaColors.EditorBar).testTag("studio.footer"), state = scroll,
        contentPadding = PaddingValues(horizontal = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        items(tools, key = { it.id }) { tool -> if (layer == null) AddButton(tool) else ToolButton(tool) }
    }
}

/** Aurea PC: as mesmas ferramentas da camada em pé, ao lado dos controles; a do painel aberto fica acesa. */
@Composable
private fun StudioRail(store: EditorStore, ui: EditorUi, layer: LayerRow, actions: StudioActions, modifier: Modifier) {
    val many = store.selection.size > 1
    val tools = if (!many) actions.tools(layer) else buildList {
        if (store.precompDepth < StudioMaxDepth) add(StudioTool("group", EditIcon.GroupLayers, R.string.studio_group) { store.changeLayerSelectMode(false); store.precompose() })
        add(StudioTool("duplicate", EditIcon.Duplicate, R.string.edit_clip_duplicate) { store.duplicateLayers(); store.changeLayerSelectMode(false) })
        add(StudioTool("delete", EditIcon.Delete, R.string.edit_clip_delete) { store.deleteLayers(); store.changeLayerSelectMode(false) })
    }
    // Cada camada abre o trilho no topo: a lista se prende ao primeiro item visível e, ao trocar
    // de camada, escondia as ferramentas novas em cima dele.
    val tool3D = when (com.aurea.aurea.editor.panels.Element3DRequest.face) {
        com.aurea.aurea.editor.panels.Face3D.Object -> "edit"
        com.aurea.aurea.editor.panels.Face3D.Material -> "color3d"
        com.aurea.aurea.editor.panels.Face3D.Scene -> "environment"
        else -> null
    }
    val rail = androidx.compose.runtime.key(layer.id, many) { androidx.compose.foundation.lazy.rememberLazyListState() }
    androidx.compose.foundation.lazy.LazyColumn(modifier.background(AureaColors.EditorBar).testTag("studio.rail"), state = rail, contentPadding = PaddingValues(vertical = 4.dp)) {
        items(tools, key = { it.id }) { tool ->
            Box(Modifier.fillMaxWidth().height(54.dp), contentAlignment = Alignment.Center) { ToolButton(tool, active = !many && ui.panel != null && (StudioToolPanels[tool.id] == ui.panel || ui.panel == EditorPanel.Element3D && tool.id == tool3D)) }
        }
    }
}

@Composable
private fun AddButton(tool: StudioTool) {
    val label = stringResource(tool.label)
    Column(
        Modifier.padding(horizontal = 2.dp).height(76.dp).widthIn(min = 68.dp, max = 112.dp).clip(RoundedCornerShape(12.dp)).background(AureaColors.EditorRowPill)
            .testTag("studio.add.${tool.id}").semantics(mergeDescendants = true) { contentDescription = label; role = Role.Button }
            .tocavel(shrink = .92f, haptic = true, onClick = tool.action).padding(horizontal = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
    ) {
        EditToolIcon(tool.icon, AureaColors.Text, 24.dp)
        Spacer(Modifier.height(8.dp))
        Text(label, style = AureaType.of(10.5f, FontWeight.W500, color = AureaColors.Muted), maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
    }
}

@Composable
private fun ToolButton(tool: StudioTool, enabled: Boolean = true, active: Boolean = false) {
    val label = stringResource(tool.label)
    val color = if (!enabled) AureaColors.Disabled else if (active) AureaColors.Accent else AureaColors.Text
    Column(
        Modifier.widthIn(min = 62.dp, max = 120.dp).fillMaxHeight().testTag("studio.tool.${tool.id}")
            .semantics(mergeDescendants = true) { contentDescription = label; role = Role.Button; if (active) selected = true }
            .tocavel(enabled = enabled, shrink = .92f, haptic = true, onClick = tool.action).padding(horizontal = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center,
    ) {
        EditToolIcon(tool.icon, color, 23.dp)
        Spacer(Modifier.height(5.dp))
        Text(label, style = AureaType.of(11f, FontWeight.W500, color = color), maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center)
    }
}

private enum class StudioSheet { Speed, Interpolate }

private class StudioActions(val media: () -> Unit, val music: () -> Unit, val add: () -> List<StudioTool>, val tools: (LayerRow) -> List<StudioTool>) {
    var sheet by mutableStateOf<StudioSheet?>(null)
    /** A biblioteca de transições do corte ao lado da camada escolhida. */
    var transitions by mutableStateOf(false)
}

@Composable
private fun rememberStudioActions(store: EditorStore, ui: EditorUi): StudioActions {
    // O seletor de fotos do sistema para em ~100 itens; o de documentos, o mesmo da
    // galeria do editor, não tem teto (200 fotos de uma vez).
    val media = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris: List<Uri> ->
        if (uris.isNotEmpty()) store.importMediaBatch(uris)
    }
    // Sobreposição: luzes, poeira e vazamentos filmados no preto entram em Tela (Screen = 4).
    val overlay = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris: List<Uri> ->
        if (uris.isNotEmpty()) store.importMediaBatch(uris, blendMode = 4)
    }
    val music = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? -> if (uri != null) store.importAudio(uri) }
    var target by remember { mutableLongStateOf(0L) }
    val replace = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri: Uri? -> if (uri != null && target != 0L) store.replaceMedia(target, uri) }
    val replaceSound = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? -> if (uri != null && target != 0L) store.replaceMedia(target, uri) }
    val visual = PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageAndVideo)
    val visuals = arrayOf("image/*", "video/*")
    return remember(store, ui) {
        lateinit var actions: StudioActions
        fun pause() { if (store.playing) store.pause() }
        fun open(panel: EditorPanel) = openPanel(store, ui, panel)
        val pickMedia = { pause(); media.launch(visuals) }
        val pickMusic = { pause(); music.launch(arrayOf("audio/*")) }
        val add: () -> List<StudioTool> = {
            buildList {
                add(StudioTool("media", EditIcon.Media, R.string.studio_media, pickMedia))
                if (store.precompDepth == 0) add(StudioTool("music", EditIcon.Music, R.string.edit_audio_music, pickMusic))
                add(StudioTool("fx", EditIcon.Effects, R.string.studio_fx) { pause(); if (store.addAdjustmentLayer() != null) ui.effectsBrowser = true })
                add(StudioTool("text", EditIcon.Text, R.string.edit_dock_text) { openAdd(store, ui, AddTab.Text) })
                add(StudioTool("shapes", EditIcon.Shapes, R.string.studio_shapes) { openAdd(store, ui, AddTab.Shape) })
                add(StudioTool("models", EditIcon.Cube, R.string.studio_models) { openAdd(store, ui, AddTab.Model3D) })
                add(StudioTool("particles", EditIcon.Particles, R.string.panel_particulas) { pause(); if (store.addParticles(20) >= 0) open(EditorPanel.Particles) })
                add(StudioTool("null", EditIcon.NullObject, R.string.sh_add_null) { pause(); store.addNull(false) })
                add(StudioTool("camera", EditIcon.CameraView, R.string.app_layer_type_camera) { pause(); store.addCamera() })
                add(StudioTool("overlays", EditIcon.Overlay, R.string.studio_overlays) { pause(); overlay.launch(visuals) })
                add(StudioTool("sounds", EditIcon.Waveform, R.string.studio_sounds) { pause(); ui.audioBrowser = true })
            }
        }
        val tools: (LayerRow) -> List<StudioTool> = { layer ->
            val transform = StudioTool("transform", EditIcon.Transform, R.string.edit_clip_transform) { open(EditorPanel.Transform) }
            val fx = StudioTool("fx", EditIcon.Effects, R.string.studio_fx) { open(EditorPanel.Effects) }
            val preset = StudioTool("preset", EditIcon.Presets, R.string.studio_preset) { open(EditorPanel.Presets) }
            val blend = StudioTool("blend", EditIcon.Blend, R.string.studio_blend) { open(EditorPanel.Appearance) }
            val volume = StudioTool("volume", EditIcon.Speaker, R.string.edit_clip_volume) { StudioRequests.fades = false; open(EditorPanel.Audio) }
            val cutout = StudioTool("cutout", EditIcon.Cutout, R.string.studio_cutout) { pause(); if (store.removeBackground(layer.id)) open(EditorPanel.Effects) }
            val swap = StudioTool("replace", EditIcon.Replace, R.string.edit_clip_replace) {
                pause()
                target = layer.id
                if (layer.kind == LayerType.Audio.kind) replaceSound.launch(arrayOf("audio/*")) else replace.launch(visual)
            }
            val textMotion = StudioTool("textMotion", EditIcon.TextMotion, R.string.studio_text_animation) { StudioRequests.textTab = 3; StudioRequests.textMotion = 0; open(EditorPanel.Text) }
            // Só no trilho do PC: no telefone os dois estão na grade da camada e no menu ⋯.
            val pc = com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe
            val live2d = StudioTool("live2d", EditIcon.Person, R.string.l2d_short) { pause(); open(EditorPanel.Character) }.takeIf { pc }
            // O 3D do PC: um botão por assunto (Objeto, Cor, Ambiente), como na grade do telefone.
            fun three(face: com.aurea.aurea.editor.panels.Face3D) { com.aurea.aurea.editor.panels.Element3DRequest.face = face; open(EditorPanel.Element3D) }
            val color3D = StudioTool("color3d", EditIcon.Adjust, R.string.studio_color) { three(com.aurea.aurea.editor.panels.Face3D.Material) }.takeIf { pc }
            val environment = StudioTool("environment", EditIcon.Bulb, R.string.sh_dock_environment) { three(com.aurea.aurea.editor.panels.Face3D.Scene) }.takeIf { pc }
            fun edit(action: () -> Unit) = StudioTool("edit", EditIcon.Pencil, R.string.studio_edit, action)
            buildList {
                when {
                    layer.kind == LayerType.Audio.kind -> {
                        add(swap)
                        add(StudioTool("fade", EditIcon.Fade, R.string.studio_fade) { StudioRequests.fades = true; open(EditorPanel.Audio) })
                        add(volume)
                    }
                    layer.adjustment || layer.kind == LayerType.Adjustment.kind -> addAll(listOf(fx, blend))
                    layer.kind == LayerType.Image.kind -> addAll(listOfNotNull(transform, fx, live2d, preset, cutout, swap, blend))
                    layer.kind == LayerType.Video.kind -> {
                        addAll(listOf(transform, fx, preset, cutout, swap))
                        add(StudioTool("speed", EditIcon.Speed, R.string.edit_clip_speed) { pause(); actions.sheet = StudioSheet.Speed })
                        if (store.precompDepth == 0) add(StudioTool("splitAudio", EditIcon.Extract, R.string.studio_split_audio) { pause(); store.extractAudio(layer.id) })
                        add(volume)
                        add(StudioTool("interpolate", EditIcon.Interpolate, R.string.studio_interpolate) { pause(); actions.sheet = StudioSheet.Interpolate })
                        add(blend)
                    }
                    layer.kind == LayerType.Text.kind -> {
                        add(edit { pause(); StudioRequests.textTab = 0; open(EditorPanel.Text); store.openTextEdit() })
                        add(textMotion)
                        addAll(listOf(transform, fx, preset, blend))
                    }
                    layer.kind == LayerType.Shape.kind -> {
                        add(edit { open(if (store.isDrawingLayer) EditorPanel.Drawing else if (store.isVectorLayer) EditorPanel.EditPoints else EditorPanel.ShapeEdit) })
                        addAll(listOf(transform, fx, preset, blend))
                    }
                    layer.kind == LayerType.Group.kind -> {
                        if (live2d != null && store.characterInfo(layer.id)?.exists == true) add(live2d)
                        add(StudioTool("enter", EditIcon.EnterGroup, R.string.studio_enter_group) { pause(); store.openPrecomp(layer.id) })
                        add(StudioTool("ungroup", EditIcon.Ungroup, R.string.studio_ungroup) { pause(); store.ungroupPrecomp(layer.id) })
                        addAll(listOf(transform, fx, preset, blend, volume))
                    }
                    layer.kind == LayerType.Particles.kind -> addAll(listOf(edit { open(EditorPanel.Particles) }, transform))
                    layer.kind == LayerType.Model3D.kind -> addAll(listOfNotNull(edit { if (pc) three(com.aurea.aurea.editor.panels.Face3D.Object) else open(EditorPanel.Element3D) }, color3D, environment, textMotion.takeIf { store.text3d != null }, transform, fx, preset, blend))
                    else -> addAll(listOf(transform, fx, preset))
                }
                if (layer.kind != LayerType.Audio.kind && store.precompDepth < StudioMaxDepth)
                    add(StudioTool("group", EditIcon.GroupLayers, R.string.studio_group) { pause(); store.precompose(listOf(layer.id)) })
                // Daqui para a frente, o que só o AUREA tem.
                // Na ordem: cor (toda camada com imagem), depois o que é de vídeo e de corte.
                if (layer.kind == LayerType.Video.kind) add(StudioTool("autoEdit", EditIcon.Sequence, R.string.autoedit_title) { pause(); store.autoEdit.open(layer.id) })
                // 1.2.0: Biblioteca de edits — o edit de letra sobre esta música.
                if (layer.kind == LayerType.Audio.kind || layer.kind == LayerType.Video.kind)
                    add(StudioTool("edits", EditIcon.TextMotion, R.string.edits_tool) { pause(); store.lyricEdits.open(layer.id) })
                if (!layer.cutAdjustment && (layer.adjustment || layer.kind in intArrayOf(1, 2, 4, 5, 7, 10, 12))) {
                    add(StudioTool("filters", EditIcon.Filters, R.string.edit_dock_filters) { open(EditorPanel.Filters) })
                    add(StudioTool("adjust", EditIcon.Adjust, R.string.edit_dock_adjust) { open(EditorPanel.Adjust) })
                }
                if (layer.kind == LayerType.Video.kind) add(StudioTool("freeze", EditIcon.Freeze, R.string.edit_clip_freeze) { pause(); store.freezeFrame(layer.id) })
                if (!layer.adjustment && layer.kind in intArrayOf(LayerType.Video.kind, LayerType.Image.kind, LayerType.Group.kind))
                    add(StudioTool("transitions", EditIcon.Fade, R.string.ae_transitions) { pause(); actions.transitions = true })
                if (layer.cutAdjustment) add(StudioTool("transition", EditIcon.Sequence, R.string.cut_library_edit_transition) { ui.editingCutTransition = layer.id })
                if (layer.kind == LayerType.Text.kind || layer.kind == LayerType.Shape.kind)
                    add(StudioTool("color", EditIcon.Adjust, R.string.studio_color) { open(if (store.isVectorLayer) EditorPanel.VectorFill else EditorPanel.Shape) })
                if (layer.kind == LayerType.Camera.kind) add(StudioTool("lens", EditIcon.CameraView, R.string.om_ap_cam_title) { open(EditorPanel.Camera) })
                if (!layer.adjustment && layer.kind in intArrayOf(1, 2, 4, 5, 12)) add(StudioTool("mask", EditIcon.Mask, R.string.edit_clip_mask) { open(EditorPanel.Mask) })
            }
        }
        StudioActions(pickMedia, pickMusic, add, tools).also { actions = it }
    }
}

/** Velocidade (Linear, Curva, Remapear) e Interpolar (o quadro entre dois quadros da fonte). */
@Composable
private fun StudioChoiceSheet(store: EditorStore, ui: EditorUi, actions: StudioActions) {
    val speed = actions.sheet == StudioSheet.Speed
    val current = if (speed) store.speedCurve?.getOrNull(5)?.toInt() ?: 0 else store.detail?.frameBlendMode ?: 0
    val options = if (speed) listOf(
        R.string.studio_speed_linear to R.string.studio_speed_linear_hint,
        R.string.panel_curva to R.string.studio_speed_curve_hint,
        R.string.remap_linha_tempo to R.string.studio_speed_remap_hint,
    ) else listOf(R.string.panel_repetir_quadro to null, R.string.panel_misturar to null, R.string.panel_movimento_suave to null)
    AureaModalSheet(onDismiss = { actions.sheet = null }) {
        Column(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 20.dp).testTag("studio.sheet")) {
            Text(stringResource(if (speed) R.string.edit_clip_speed else R.string.studio_interpolate), style = AureaType.of(16f, FontWeight.W700),
                modifier = Modifier.padding(bottom = 10.dp).semantics { heading() })
            options.forEachIndexed { mode, (title, hint) ->
                val on = mode == current
                Column(
                    Modifier.fillMaxWidth().padding(vertical = 4.dp).clip(RoundedCornerShape(12.dp)).background(if (on) AureaColors.AccentDim else AureaColors.SurfaceHigh)
                        .testTag("studio.sheet.$mode").semantics(mergeDescendants = true) { selected = on }
                        .tocavel(shrink = .98f, role = Role.RadioButton) {
                            actions.sheet = null
                            if (speed) { store.setSpeedMode(mode); openPanel(store, ui, EditorPanel.Speed) } else store.setFrameBlend(mode)
                        }.padding(horizontal = 14.dp, vertical = 12.dp),
                ) {
                    Text(stringResource(title), style = AureaType.of(14f, FontWeight.W600, color = if (on) AureaColors.Accent else AureaColors.Text))
                    if (hint != null) Text(stringResource(hint), style = AureaType.of(12f, color = AureaColors.Muted), modifier = Modifier.padding(top = 2.dp))
                }
            }
        }
    }
}
