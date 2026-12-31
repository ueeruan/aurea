package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.TextButton
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.MenuEntry
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

/**
 * 0.4.1 (mockup "interface 03"): as pílulas flutuantes no canto sup-dir do palco —
 * o "olho" (esconde contorno e alças) e o zoom "NN%" (tocar volta a 100 %). Vidro
 * escuro de 32 com fio de 8 %; aceso = destaque. Somem com a coluna de modos aberta
 * (ela ocupa o mesmo canto).
 *
 * 1.1.4 (pedido da testadora): a grade (e a aparência dela), o atalho da Cena 3D e
 * a vista (câmera) saíram daqui e moram só na coluna de modos ([ViewModeColumn]):
 * a grade tinha botão nos dois lugares e o palco ficava cheio de pílulas.
 */
@Composable
internal fun StageFloatPills(store: EditorStore, modifier: Modifier) {
    // Fora da barra de reprodução, o painel de vista mora aqui, no canto onde a coluna dele abre.
    val view = amFlowOn && "viewModes" !in appCustomization().transport.visible
    if (ViewModes.columnOpen) {
        // Aberta, a coluna ocupa o canto: o botão encosta nela para fechar.
        if (view) StageViewButton(modifier.padding(top = 10.dp, end = viewModeColumnWidth(LocalConfiguration.current.screenWidthDp)))
        return
    }
    // UI v2 (imagem do dono): palco limpo. O olho mora na coluna de modos; o zoom só aparece ampliado.
    if (amFlowOn && StageView.zoom == 1f) {
        if (view) StageViewButton(modifier.padding(top = 10.dp))
        return
    }
    val on = stringResource(R.string.common_on)
    val off = stringResource(R.string.common_off)
    if (view) StageViewButton(modifier.padding(top = 10.dp))
    Column(modifier.padding(top = if (view) 62.dp else 12.dp, end = 10.dp), verticalArrangement = Arrangement.spacedBy(6.dp), horizontalAlignment = Alignment.End) {
        // O "olho": esconde o contorno e as alças da seleção (aceso = escondido).
        if (!amFlowOn) FloatPill("stage.pill.overlay", stringResource(R.string.om_vm_overlay), if (ViewModes.hideOverlay) on else off, ViewModes.hideOverlay, {
            ViewModes.hideOverlay = !ViewModes.hideOverlay
        }) { tint -> CupertinoIcon(if (ViewModes.hideOverlay) CupertinoGlyph.EyeSlash else CupertinoGlyph.Eye, 16.dp, tint) }
        val percent = stringResource(R.string.common_percent, StageZoomMath.percent(StageView.zoom))
        FloatPill("stage.pill.zoom", percent, null, StageView.zoom != 1f, { StageView.zoomTo(store, 1f) }, wide = true) { tint ->
            Text(percent, maxLines = 1, style = AureaType.Base.merge(TextStyle(fontSize = 10.sp, fontWeight = FontWeight.W600, color = tint)).merge(AureaType.Tabular))
        }
    }
}

/** Abre e fecha a coluna de modos de vista (par do botão de zoom do outro canto). */
@Composable
private fun StageViewButton(modifier: Modifier) {
    val open = ViewModes.columnOpen
    val label = stringResource(R.string.om_tr_view_modes)
    val state = stringResource(if (open) R.string.common_on else R.string.common_off)
    Box(
        modifier.size(48.dp).testTag("transport.viewModes")
            .semantics { contentDescription = label; stateDescription = state; role = Role.Button }
            .tocavel(haptic = true) { ViewModes.columnOpen = !open },
        contentAlignment = Alignment.Center,
    ) {
        if (AureaSkin.on) Box(Modifier.size(36.dp).background(AureaColors.Chip, CircleShape))
        TransportGlyph(TransportIcon.Sidebar, 17.dp, if (open) AureaColors.Accent else AureaColors.Text)
    }
}

/**
 * A engrenagem ao lado do girador da grade (coluna de modos). 1.1.4: o diálogo
 * mora FORA do popup do girador ([GridAppearanceDialog] na coluna): fechar o
 * popup não leva o diálogo junto.
 */
@Composable
internal fun GridAppearanceButton() {
    FloatPill("stage.grid.appearance", stringResource(R.string.preview_grid_appearance), null, false, {
        ViewModes.spacingOpen = false
        ViewModes.appearanceOpen = true
    }) {
        CupertinoIcon(CupertinoGlyph.Gear, 16.dp, it)
    }
}

/** "Aparência da grade": mesclagem, espaçamento (1.1.4) e cor; tudo vale no "Salvar". */
@Composable
internal fun GridAppearanceDialog() {
    if (!ViewModes.appearanceOpen) return
    var look by remember { mutableStateOf(ViewModes.gridAppearance) }
    // 1.1.4: o espaçamento voltou para a aparência (a testadora não achava o girador
    // da coluna); salvo junto com cor e mesclagem no "Salvar".
    var spacing by remember { mutableIntStateOf(ViewModes.gridSpacing) }
    var menu by remember { mutableStateOf(false) }
    AlertDialog(
        onDismissRequest = { ViewModes.appearanceOpen = false },
        title = { Text(stringResource(R.string.preview_grid_appearance)) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Box {
                    val label = stringResource(R.string.preview_grid_blend)
                    val mode = stringResource(look.blend.label)
                    OutlinedButton(onClick = { menu = true }, modifier = Modifier.testTag("stage.grid.blend")
                        .semantics { contentDescription = "$label, $mode" }) { Text(mode) }
                    DropdownMenu(expanded = menu, onDismissRequest = { menu = false }) {
                        GridBlend.entries.forEach { blend ->
                            DropdownMenuItem(text = { Text(stringResource(blend.label)) }, onClick = {
                                look = look.copy(blend = blend); menu = false
                            })
                        }
                    }
                }
                GridSpacingField(spacing) { spacing = it }
                if (look.blend != GridBlend.HighContrast) {
                    Text(stringResource(R.string.preview_grid_color))
                    val color = remember(look.rgb) { floatArrayOf((look.rgb shr 16 and 255) / 255f, (look.rgb shr 8 and 255) / 255f, (look.rgb and 255) / 255f, 1f) }
                    com.aurea.aurea.ui.ds.EmbeddedColorPicker(color, onColor = { v ->
                        fun byte(i: Int) = kotlin.math.round(v[i].coerceIn(0f, 1f) * 255).toInt()
                        look = look.copy(rgb = (byte(0) shl 16) or (byte(1) shl 8) or byte(2))
                    }, modifier = Modifier.fillMaxWidth().height(190.dp), withAlpha = false)
                }
            }
        },
        confirmButton = {
            TextButton(onClick = {
                ViewModes.changeGridAppearance(look)
                ViewModes.changeGridSpacing(spacing)
                ViewModes.appearanceOpen = false
            }) { Text(stringResource(R.string.common_save)) }
        },
        dismissButton = { TextButton(onClick = { ViewModes.appearanceOpen = false }) { Text(stringResource(R.string.common_cancel)) } },
        containerColor = AureaColors.EditorTopBar,
        titleContentColor = AureaColors.Text,
        textContentColor = AureaColors.Text,
    )
}

/** Nome de cada vista do AE (o índice é o modo de `Engine::set_view_mode`). */
@Composable
internal fun viewModeName(mode: Int): String = when (mode) {
    0 -> stringResource(R.string.om_view_active)
    1 -> stringResource(R.string.om_view_default)
    2 -> stringResource(R.string.om_view_front)
    3 -> stringResource(R.string.om_view_back)
    4 -> stringResource(R.string.om_view_left)
    5 -> stringResource(R.string.om_view_right)
    6 -> stringResource(R.string.om_view_top)
    7 -> stringResource(R.string.om_view_bottom)
    else -> stringResource(R.string.om_view_custom, mode - 7)
}

/**
 * 1.1.4: o espaçamento da grade dentro da "Aparência da grade" — − · régua · +
 * e o valor em px da composição (5 a 500). O − e o + andam de 1 em 1 (ajuste
 * fino); a régua vai rápido. Só muda o rascunho: vale no "Salvar".
 */
@Composable
private fun GridSpacingField(value: Int, onValue: (Int) -> Unit) {
    val label = stringResource(R.string.om_vm_grid_spacing)
    val less = stringResource(R.string.preview_grid_spacing_less)
    val more = stringResource(R.string.preview_grid_spacing_more)
    val shown = stringResource(R.string.common_pixels, value)
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, modifier = Modifier.weight(1f))
            Text(shown, style = AureaType.Base.merge(TextStyle(fontWeight = FontWeight.W600, color = AureaColors.Accent)).merge(AureaType.Tabular))
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box(
                Modifier.size(40.dp).testTag("stage.grid.spacing.less")
                    .semantics { contentDescription = less; role = Role.Button }
                    .tocavel(enabled = value > ViewModes.GRID_MIN, haptic = true) { onValue((value - 1).coerceAtLeast(ViewModes.GRID_MIN)) },
                contentAlignment = Alignment.Center,
            ) { CupertinoIcon(CupertinoGlyph.Minus, 16.dp, AureaColors.Text) }
            Slider(
                value = value.toFloat(),
                onValueChange = { onValue(kotlin.math.round(it).toInt().coerceIn(ViewModes.GRID_MIN, ViewModes.GRID_MAX)) },
                valueRange = ViewModes.GRID_MIN.toFloat()..ViewModes.GRID_MAX.toFloat(),
                modifier = Modifier.weight(1f).testTag("stage.grid.spacing")
                    .semantics { contentDescription = label; stateDescription = shown },
            )
            Box(
                Modifier.size(40.dp).testTag("stage.grid.spacing.more")
                    .semantics { contentDescription = more; role = Role.Button }
                    .tocavel(enabled = value < ViewModes.GRID_MAX, haptic = true) { onValue((value + 1).coerceAtMost(ViewModes.GRID_MAX)) },
                contentAlignment = Alignment.Center,
            ) { CupertinoIcon(CupertinoGlyph.Plus, 16.dp, AureaColors.Text) }
        }
    }
}

/**
 * 0.4.6: a vista do palco como no After Effects — câmera ativa (a do export),
 * câmera padrão, as seis ortogonais e três personalizadas. Só a prévia muda.
 * 1.1.4: o menu abre pela célula da vista na coluna de modos (saiu das pílulas).
 */
@Composable
internal fun ViewModeMenu(store: EditorStore, expanded: Boolean, onDismiss: () -> Unit) {
    val mode = store.viewMode
    val names = (0 until 11).map { viewModeName(it) }
    val entry = { i: Int -> MenuEntry.Item(names[i], selected = i == mode, checked = i == mode, tag = "stage.view.$i") { store.selectViewMode(i) } }
    AnchoredMenu(
        expanded = expanded, onDismiss = onDismiss, alignEnd = true, tag = "stage.view.menu",
        entries = buildList {
            add(MenuEntry.Header(stringResource(R.string.om_view_title)))
            add(entry(0)); add(entry(1))
            add(MenuEntry.Divider)
            for (i in 2..7) add(entry(i))
            add(MenuEntry.Divider)
            for (i in 8..10) add(entry(i))
        },
    )
}

/** Nome da vista no canto do palco (como o rótulo do visualizador do AE); some na câmera ativa. */
@Composable
internal fun StageViewLabel(store: EditorStore, modifier: Modifier) {
    val mode = store.viewMode
    if (mode == 0 || store.sceneEditor) return
    Text(viewModeName(mode), modifier.padding(start = 10.dp, bottom = 8.dp).clip(RoundedCornerShape(8.dp))
        .background(Color(0xD9141416)).padding(horizontal = 8.dp, vertical = 4.dp),
        style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, fontWeight = FontWeight.W600, color = AureaColors.Accent)))
}

@Composable
private fun FloatPill(
    tag: String,
    label: String,
    state: String?,
    active: Boolean,
    onTap: () -> Unit,
    wide: Boolean = false,
    content: @Composable (Color) -> Unit,
) {
    val shape = RoundedCornerShape(16.dp)
    val tint = if (active) AureaColors.Accent else AureaColors.Muted
    Box(
        Modifier
            .then(if (wide) Modifier.size(width = 48.dp, height = 32.dp) else Modifier.size(32.dp))
            .clip(shape)
            .background(Color(0xD9141416))
            .border(1.dp, if (active) AureaColors.Accent else Color.White.copy(alpha = 0.08f), shape)
            .testTag(tag)
            .semantics {
                contentDescription = label
                role = Role.Button
                if (state != null) stateDescription = state
            }
            .tocavel(haptic = true, onClick = onTap),
        contentAlignment = Alignment.Center,
    ) { content(tint) }
}
