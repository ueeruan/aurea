package com.aurea.aurea.home

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.toggleable
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.clickable
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.zIndex
import com.aurea.aurea.R
import com.aurea.aurea.editor.ADD_BAR_CAPTIONS
import com.aurea.aurea.editor.AddBarIcon
import com.aurea.aurea.editor.AddTab
import com.aurea.aurea.editor.AppCustomization
import com.aurea.aurea.editor.AppCustomizationState
import com.aurea.aurea.editor.ButtonOrder
import com.aurea.aurea.editor.ButtonSize
import com.aurea.aurea.editor.LayerSlot
import com.aurea.aurea.editor.TransportGlyph
import com.aurea.aurea.editor.TransportIcon
import com.aurea.aurea.editor.appCustomization
import com.aurea.aurea.editor.slotGlyph
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.platform.PlatformFeatures
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon

// =============================================================================
// 1.1.5: Ajustes › Geral › Personalizar o app (par do CustomizeAppView no iOS).
// Reordenar (arrastar pela alça ou as setas, que também servem ao leitor de
// tela), esconder, tamanho dos botões, nomes sob os ícones, tema (atalho para a
// seção que já existe) e os favoritos que o app já tem. Grava em
// `AppCustomizationState` (SharedPreferences `aurea.customize`).
// =============================================================================

/** Um botão na lista: id da ordem, nome e ícone. */
private class CustomItem(val id: String, val label: String, val icon: @Composable (Color) -> Unit)

private val ROW_HEIGHT = 52.dp

@Composable
internal fun CustomizeAppScreen(store: EditorStore, onDismiss: () -> Unit, onTheme: () -> Unit) {
    val context = LocalContext.current
    val custom = appCustomization()
    fun save(next: AppCustomization) = AppCustomizationState.update(context, next)
    val resetDone = stringResource(R.string.cust_reset_done)
    fun reset(next: AppCustomization) {
        save(next)
        store.showToast(resetDone)
    }

    val addItems = addBarItems()
    val toolItems = layerToolItems()
    val transportItems = transportItems()

    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        BackHandler(onBack = onDismiss)
        Column(Modifier.fillMaxSize().background(AureaColors.HomeDrawer).safeDrawingPadding().testTag("customize.screen")) {
            SettingsHeader(stringResource(R.string.cust_title), onDismiss, tag = "customize.header", back = true)
            Column(
                Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState())
                    .padding(horizontal = 12.dp, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                GroupNote(stringResource(R.string.cust_intro))

                // Botões: tamanho, nomes e o tema (que já existe nos Ajustes).
                Column {
                    GroupHeader(stringResource(R.string.cust_group_look))
                    Group {
                        val sizeNames = ButtonSize.entries.associateWith { stringResource(sizeLabel(it)) }
                        SegmentedRow(
                            stringResource(R.string.cust_size), ButtonSize.entries, custom.buttonSize,
                            { sizeNames.getValue(it) },
                        ) { save(custom.copy(buttonSize = it)) }
                        GroupDivider()
                        CustomSwitchRow(
                            stringResource(R.string.cust_labels), stringResource(R.string.cust_labels_note),
                            custom.showLabels, "customize.labels",
                        ) { save(custom.copy(showLabels = it)) }
                        GroupDivider()
                        TapRow(stringResource(R.string.settings_group_theme), stringResource(R.string.cust_theme_note),
                            tag = "customize.theme", onClick = onTheme)
                        GroupDivider()
                        ResetRow("customize.look.reset") {
                            reset(custom.copy(buttonSize = ButtonSize.Normal, showLabels = true))
                        }
                    }
                }

                // 1.2.5: fonte da interface e imagem atrás da linha do tempo e do gráfico.
                AppAppearanceSection(store)

                ReorderSection(
                    header = stringResource(R.string.cust_group_add), note = null, tag = "customize.addBar",
                    items = addItems, order = custom.addBar, locked = emptySet(),
                    onChange = { save(custom.copy(addBar = it)) },
                    onReset = { reset(custom.copy(addBar = ButtonOrder(AppCustomization.ADD_BAR_DEFAULT))) },
                )
                ReorderSection(
                    header = stringResource(R.string.cust_group_tools), note = stringResource(R.string.cust_tools_note),
                    tag = "customize.layerTools", items = toolItems, order = custom.layerTools, locked = emptySet(),
                    onChange = { save(custom.copy(layerTools = it)) },
                    onReset = { reset(custom.copy(layerTools = ButtonOrder(AppCustomization.LAYER_TOOLS_DEFAULT))) },
                )
                ReorderSection(
                    header = stringResource(R.string.cust_group_transport), note = stringResource(R.string.cust_transport_note),
                    tag = "customize.transport", items = transportItems, order = custom.transport,
                    locked = AppCustomization.TRANSPORT_LOCKED,
                    onChange = { save(custom.copy(transport = it)) },
                    onReset = { reset(custom.copy(transport = ButtonOrder(AppCustomization.TRANSPORT_DEFAULT))) },
                )

                // Favoritos: os que o app já tem (efeitos e busca de comandos), sem sistema paralelo.
                Column {
                    GroupHeader(stringResource(R.string.cust_group_favorites))
                    Group {
                        Text(
                            stringResource(R.string.cust_favorites_count, store.effectPrefs.favoriteRefs.size),
                            style = OmegaHomeType.DrawerLabel,
                            modifier = Modifier.fillMaxWidth().padding(horizontal = 15.dp, vertical = 12.dp).testTag("customize.favorites"),
                        )
                        GroupNote(stringResource(R.string.cust_favorites_note))
                    }
                }

                Group {
                    ResetRow("customize.resetAll", stringResource(R.string.cust_reset_all)) { reset(AppCustomization.DEFAULT) }
                }
                Spacer(Modifier.height(12.dp))
            }
        }
    }
}

private fun sizeLabel(size: ButtonSize) = when (size) {
    ButtonSize.Compact -> R.string.cust_size_compact
    ButtonSize.Normal -> R.string.cust_size_normal
    ButtonSize.Large -> R.string.cust_size_large
}

@Composable
private fun addBarItems(): List<CustomItem> = AppCustomization.ADD_BAR_DEFAULT.mapNotNull { id ->
    if (id == ADD_BAR_CAPTIONS) {
        CustomItem(id, stringResource(R.string.panel_legendas)) { c -> CupertinoIcon(CupertinoGlyph.CaptionsBubble, 20.dp, c) }
    } else {
        val tab = AddTab.entries.firstOrNull { it.name == id } ?: return@mapNotNull null
        CustomItem(id, stringResource(tab.label)) { c -> AddBarIcon(tab, 20.dp, c) }
    }
}

@Composable
private fun layerToolItems(): List<CustomItem> = LayerSlot.entries.mapNotNull { slot ->
    // O 3D Sculpting só existe no Aurea PC.
    if (slot == LayerSlot.CameraSculpt && !PlatformFeatures.desktopAe) return@mapNotNull null
    val label = stringResource(when (slot) {
        LayerSlot.ColorFill -> R.string.sh_dock_color_fill
        LayerSlot.BorderShadow -> R.string.om_lp_border_shadow
        LayerSlot.BlendOpacity -> R.string.panel_mistura_opacidade
        LayerSlot.MoveTransform -> R.string.om_lp_move_transform
        LayerSlot.Edit -> R.string.cust_tool_edit
        LayerSlot.Presets -> R.string.sh_dock_presets
        LayerSlot.Effects -> R.string.sh_dock_effects
        LayerSlot.CutTransition -> R.string.cut_library_edit_transition
        LayerSlot.Mask -> R.string.sh_dock_mask
        LayerSlot.MotionSculpt -> R.string.sculpt_title
        LayerSlot.CameraSculpt -> R.string.camera_sculpt_title
        LayerSlot.Ungroup -> R.string.lp_undo_precomp
        LayerSlot.LyricEdits -> R.string.edits_tool
        LayerSlot.Live2D -> R.string.l2d_short
        LayerSlot.Environment -> R.string.s3d_env_title
    })
    val glyph = slotGlyph(slot, null)
    CustomItem(slot.tag, label) { c -> CupertinoIcon(glyph, 20.dp, c) }
}

@Composable
private fun transportItems(): List<CustomItem> = AppCustomization.TRANSPORT_DEFAULT.map { id ->
    val (label, icon) = when (id) {
        "undo" -> R.string.editor_desfazer to TransportIcon.Undo
        "redo" -> R.string.editor_refazer to TransportIcon.Redo
        "quality" -> R.string.studio_quality to TransportIcon.Speed
        "previous" -> R.string.cust_tr_previous to TransportIcon.Previous
        "play" -> R.string.editor_reproduzir to TransportIcon.Play
        "next" -> R.string.cust_tr_next to TransportIcon.Next
        "marker" -> R.string.cust_tr_marker to TransportIcon.Bookmark
        "copyPaste" -> R.string.editor_copiar_colar to TransportIcon.Copy
        else -> R.string.om_tr_view_modes to TransportIcon.Sidebar
    }
    CustomItem(id, stringResource(label)) { c -> TransportGlyph(icon, 18.dp, c) }
}

/** Uma seção reordenável: cabeçalho, linhas (alça · ícone · nome · ▲ ▼ · mostrar) e restaurar. */
@Composable
private fun ReorderSection(
    header: String,
    note: String?,
    tag: String,
    items: List<CustomItem>,
    order: ButtonOrder,
    locked: Set<String>,
    onChange: (ButtonOrder) -> Unit,
    onReset: () -> Unit,
) {
    val byId = items.associateBy { it.id }
    val shown = order.order.mapNotNull { byId[it] }
    val currentOrder by rememberUpdatedState(order)
    val currentShown by rememberUpdatedState(shown)
    val currentChange by rememberUpdatedState(onChange)
    var dragging by remember { mutableStateOf<String?>(null) }
    var offset by remember { mutableFloatStateOf(0f) }
    val rowPx = with(LocalDensity.current) { ROW_HEIGHT.toPx() }

    Column {
        GroupHeader(header)
        Group {
            Column(Modifier.testTag(tag)) {
                shown.forEachIndexed { index, item ->
                    key(item.id) {
                        if (index > 0) GroupDivider()
                        val dragged = dragging == item.id
                        val visible = item.id !in order.hidden
                        Row(
                            Modifier.fillMaxWidth().height(ROW_HEIGHT)
                                .zIndex(if (dragged) 1f else 0f)
                                .graphicsLayer { translationY = if (dragged) offset else 0f }
                                .background(if (dragged) AureaColors.LightSurface else Color.Transparent)
                                .testTag("$tag.${item.id}"),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            val dragLabel = stringResource(R.string.cust_drag_handle, item.label)
                            Box(
                                Modifier.size(44.dp, ROW_HEIGHT)
                                    .semantics { contentDescription = dragLabel }
                                    .pointerInput(item.id) {
                                        detectDragGestures(
                                            onDragStart = { dragging = item.id; offset = 0f },
                                            onDragEnd = { dragging = null; offset = 0f },
                                            onDragCancel = { dragging = null; offset = 0f },
                                        ) { change, amount ->
                                            change.consume()
                                            offset += amount.y
                                            val list = currentShown
                                            val at = list.indexOfFirst { it.id == item.id }
                                            if (offset > rowPx / 2f && at in 0 until list.lastIndex) {
                                                currentChange(currentOrder.moveTo(item.id, list[at + 1].id))
                                                offset -= rowPx
                                            } else if (offset < -rowPx / 2f && at > 0) {
                                                currentChange(currentOrder.moveTo(item.id, list[at - 1].id))
                                                offset += rowPx
                                            }
                                        }
                                    },
                                contentAlignment = Alignment.Center,
                            ) {
                                CupertinoIcon(CupertinoGlyph.LineHorizontal3, 16.dp, AureaColors.LightTextMuted)
                            }
                            val ink = if (visible) AureaColors.LightText else AureaColors.LightTextMuted
                            Box(Modifier.size(28.dp).clearAndSetSemantics { }, contentAlignment = Alignment.Center) { item.icon(ink) }
                            Spacer(Modifier.width(8.dp))
                            Text(
                                item.label, maxLines = 1, overflow = TextOverflow.Ellipsis,
                                style = OmegaHomeType.DrawerLabel.copy(color = ink),
                                modifier = Modifier.weight(1f),
                            )
                            ArrowButton(CupertinoGlyph.ChevronUp, stringResource(R.string.cust_move_up, item.label),
                                enabled = index > 0, tag = "$tag.${item.id}.up") {
                                onChange(order.moveTo(item.id, shown[index - 1].id))
                            }
                            ArrowButton(CupertinoGlyph.ChevronDown, stringResource(R.string.cust_move_down, item.label),
                                enabled = index < shown.lastIndex, tag = "$tag.${item.id}.down") {
                                onChange(order.moveTo(item.id, shown[index + 1].id))
                            }
                            if (item.id in locked) {
                                Text(
                                    stringResource(R.string.cust_always_visible), style = OmegaHomeType.DrawerNote,
                                    modifier = Modifier.width(64.dp).padding(end = 10.dp),
                                    maxLines = 2,
                                )
                            } else {
                                val showLabel = stringResource(R.string.cust_show_item, item.label)
                                val onlyOne = visible && order.visible.size <= 1
                                Box(
                                    Modifier.padding(end = 10.dp)
                                        .testTag("$tag.${item.id}.show")
                                        .toggleable(value = visible, enabled = !onlyOne, role = Role.Switch) {
                                            onChange(order.setVisible(item.id, it, locked))
                                        }
                                        .semantics { contentDescription = showLabel },
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Box(Modifier.clearAndSetSemantics { }) {
                                        AureaSwitch(visible) { if (!onlyOne) onChange(order.setVisible(item.id, it, locked)) }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if (note != null) {
                GroupDivider()
                GroupNote(note)
            }
            GroupDivider()
            ResetRow("$tag.reset", onClick = onReset)
        }
    }
}

@Composable
private fun ArrowButton(glyph: Char, description: String, enabled: Boolean, tag: String, onClick: () -> Unit) {
    Box(
        Modifier.size(40.dp, ROW_HEIGHT).testTag(tag)
            .semantics {
                contentDescription = description
                if (!enabled) disabled()
            }
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        CupertinoIcon(glyph, 15.dp, if (enabled) AureaColors.LightText else AureaColors.LightDivider)
    }
}

/** "Restaurar padrão" (ou o texto dado) em destaque, linha de 44. */
@Composable
private fun ResetRow(tag: String, label: String? = null, onClick: () -> Unit) {
    val text = label ?: stringResource(R.string.cust_reset_section)
    Row(
        Modifier.fillMaxWidth().heightIn(min = OmegaHomeDims.DrawerRow).testTag(tag)
            .clickable(role = Role.Button, onClick = onClick)
            .padding(horizontal = 15.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        CupertinoIcon(CupertinoGlyph.ArrowCounterclockwise, 15.dp, AureaColors.LightAccentInk)
        Text(text, style = OmegaHomeType.DrawerLabel.copy(color = AureaColors.LightAccentInk))
    }
}

/** Título + nota e o interruptor (a linha inteira é o alvo, papel Switch). */
@Composable
private fun CustomSwitchRow(title: String, subtitle: String, checked: Boolean, tag: String, onChange: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = OmegaHomeDims.DrawerRow).testTag(tag)
            .toggleable(value = checked, role = Role.Switch, onValueChange = onChange)
            .semantics { contentDescription = title }
            .padding(horizontal = 15.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(title, style = OmegaHomeType.DrawerLabel)
            Spacer(Modifier.height(1.dp))
            Text(subtitle, style = OmegaHomeType.DrawerNote)
        }
        Spacer(Modifier.width(8.dp))
        Box(Modifier.clearAndSetSemantics { }) { AureaSwitch(checked, onChange) }
    }
}
