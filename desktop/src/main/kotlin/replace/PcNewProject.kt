package com.aurea.aurea.home

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.UI_MODE_EDIT
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.ColorPickerSheet
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.pc.PcFileDialogs

private val FPS = listOf("23.976", "24", "25", "29.97", "30", "50", "59.94", "60", "120")

/** Novo projeto no computador: o quadro à esquerda, as medidas à direita. Enter cria, Esc fecha. */
@Composable
internal fun PcNewProject(store: EditorStore, vm: HomeViewModel, suggested: String, onDismiss: () -> Unit) {
    var name by remember { mutableStateOf("") }
    var aspect by remember { mutableStateOf(if (vm.lastFree) null else ProjectPresets.aspectByKey(vm.defaultAspectKey)) }
    var resolution by remember { mutableStateOf(vm.defaultResolution) }
    val first = remember { if (vm.lastFree) Frame(vm.lastFreeWidth, vm.lastFreeHeight) else frameFor(ProjectPresets.aspectByKey(vm.defaultAspectKey).ratio, vm.defaultResolution) }
    var width by remember { mutableStateOf("${first.width}") }
    var height by remember { mutableStateOf("${first.height}") }
    var fps by remember { mutableStateOf(formatFps(vm.lastFps ?: vm.defaultFps.toFloat()).let { if (it == "23.98") "23.976" else it }) }
    val saved = remember { parseBackground(vm.lastBackground) }
    var background by remember { mutableStateOf(saved.first) }
    var clear by remember { mutableStateOf(saved.second) }
    var picking by remember { mutableStateOf(false) }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }

    fun side(v: String) = v.toIntOrNull()?.takeIf { it in 64..7680 }
    val w = side(width)
    val h = side(height)
    val typed = fps.replace(',', '.')
    val rate = typed.toDoubleOrNull()?.takeIf { it in 1.0..240.0 }
    val ready = w != null && h != null && rate != null
    fun use(a: AspectOption, r: Int) {
        aspect = a
        resolution = r
        frameFor(a.ratio, r).let { width = "${it.width and 1.inv()}"; height = "${it.height and 1.inv()}" }
    }
    fun create() {
        if (w == null || h == null || rate == null) return
        // 23,976 e afins são frações exatas no vídeo.
        val exact = when (typed) { "23.976", "23.98" -> 24000.0 / 1001; "29.97" -> 30000.0 / 1001; "59.94" -> 60000.0 / 1001; else -> rate }
        vm.rememberNewProject(aspect?.key, aspect?.let { resolution }, aspect == null, w, h, true, exact, background, clear)
        onDismiss()
        vm.afterEngine(store) {
            store.newProject(w, h, exact, name.trim().ifEmpty { suggested }, floatArrayOf(background[0], background[1], background[2], if (clear) 0f else 1f), UI_MODE_EDIT)
            if (vm.lightPreview) store.setPreviewScale(false, 1, 2)
        }
    }

    Dialog(onDismiss, DialogProperties(usePlatformDefaultWidth = false)) {
        val shape = RoundedCornerShape(16.dp)
        Row(Modifier.size(980.dp, 600.dp).clip(shape).background(AureaColors.EditorPanel).border(1.dp, AureaColors.Hairline, shape).onPreviewKeyEvent {
            (it.type == KeyEventType.KeyDown && (it.key == Key.Enter || it.key == Key.NumPadEnter) && !picking && ready).also { go -> if (go) create() }
        }) {
            Column(Modifier.width(380.dp).fillMaxHeight().background(AureaColors.Background).padding(28.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                BoxWithConstraints(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
                    val ratio = (w ?: 16).toFloat() / (h ?: 9)
                    val fw = minOf(maxWidth.value, maxHeight.value * ratio)
                    Box(Modifier.size(fw.dp, (fw / ratio).dp).background(if (clear) AureaColors.EditorPanelHigh else Color(background[0], background[1], background[2]), RoundedCornerShape(4.dp))
                        .border(1.dp, AureaColors.Muted, RoundedCornerShape(4.dp)))
                }
                Spacer(Modifier.height(20.dp))
                PcText(if (w != null && h != null) "$w × $h" else stringResource(R.string.pc_new_size_range), 17f, weight = FontWeight.SemiBold)
                PcText("${fps.ifBlank { "—" }} fps", 13f, AureaColors.Muted)
            }
            Column(Modifier.weight(1f).fillMaxHeight().padding(horizontal = 26.dp, vertical = 22.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    PcText(stringResource(R.string.new_project_title), 18f, weight = FontWeight.Bold, modifier = Modifier.weight(1f))
                    PcClose(Modifier, onDismiss)
                }
                Spacer(Modifier.height(12.dp))
                PcField(name, { name = it }, suggested, Modifier.fillMaxWidth(), focus = focus)
                Row(Modifier.fillMaxWidth().height(132.dp).padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    ProjectPresets.aspects.forEach { a -> FormatTile(a.ratio, a.label, stringResource(a.hint), Modifier.weight(1f), aspect?.key == a.key) { use(a, resolution) } }
                }
                Spacer(Modifier.height(8.dp))
                PcRow(stringResource(R.string.settings_resolution)) {
                    PcSegments(ProjectPresets.resolutions.map { it to if (it == 2160) "4K" else "${it}p" }, if (aspect == null) -1 else resolution) { use(aspect ?: ProjectPresets.aspects.first(), it) }
                }
                PcRow(stringResource(R.string.pc_new_size)) {
                    PcField(width, { width = it.filter(Char::isDigit).take(4); aspect = null }, "1920", Modifier.width(82.dp))
                    PcText("×", 13f, AureaColors.Muted)
                    PcField(height, { height = it.filter(Char::isDigit).take(4); aspect = null }, "1080", Modifier.width(82.dp))
                }
                PcRow(stringResource(R.string.settings_fps)) {
                    var menu by remember { mutableStateOf(false) }
                    val label = stringResource(R.string.settings_fps)
                    PcField(fps, { v -> fps = v.filter { it.isDigit() || it == '.' || it == ',' }.take(7) }, "30", Modifier.width(82.dp))
                    Box {
                        Box(Modifier.size(36.dp).semantics { contentDescription = label }.pcClick(9.dp, AureaColors.EditorRowPill, AureaColors.SurfaceHigh) { menu = true }, contentAlignment = Alignment.Center) {
                            CupertinoIcon(CupertinoGlyph.ChevronDown, 13.dp, AureaColors.Text)
                        }
                        AnchoredMenu(menu, { menu = false }, FPS.map { MenuEntry.Item("$it fps", selected = it == typed) { fps = it } }, width = 150.dp, alignEnd = true)
                    }
                }
                PcRow(stringResource(R.string.editor_plano_fundo)) {
                    NewProjectBackgrounds.forEach { (label, c) ->
                        Swatch(Color(c[0], c[1], c[2]), stringResource(label), !clear && c.indices.all { kotlin.math.abs(c[it] - background[it]) < 0.01f }) { background = c.copyOf(); clear = false }
                    }
                    Swatch(AureaColors.EditorPanelHigh, stringResource(R.string.sh_bg_transparent), clear, CupertinoGlyph.CircleLefthalfFill) { clear = true }
                    Swatch(AureaColors.EditorPanelHigh, stringResource(R.string.editor_outra_cor), false, CupertinoGlyph.Eyedropper) { picking = true }
                }
                Spacer(Modifier.weight(1f))
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    PcButton(stringResource(R.string.autoedit_title), glyph = CupertinoGlyph.WandStars) {
                        PcFileDialogs.open(PcFileDialogs.filterForMimes(arrayOf("video/*")), multiple = false) { uris ->
                            uris.firstOrNull()?.let { onDismiss(); store.autoEdit.armForProject(store.projectGeneration + 1); vm.createFromMedia(store, it) }
                        }
                    }
                    Spacer(Modifier.weight(1f))
                    PcButton(stringResource(R.string.common_cancel), onClick = onDismiss)
                    PcButton(stringResource(R.string.new_project_create), primary = true, keys = "Enter", enabled = ready) { create() }
                }
            }
        }
        if (picking) ColorPickerSheet(initial = remember { floatArrayOf(background[0], background[1], background[2], 1f) }, withAlpha = false,
            onChange = { r, g, b, _ -> background = floatArrayOf(r, g, b); clear = false }, onDone = { picking = false })
    }
}

@Composable
private fun Swatch(color: Color, label: String, on: Boolean, glyph: Char? = null, onPick: () -> Unit) =
    Box(Modifier.size(28.dp).semantics { contentDescription = label; selected = on }.border(if (on) 2.dp else 1.dp, if (on) AureaColors.Accent else AureaColors.Muted, RoundedCornerShape(8.dp))
        .pcClick(8.dp, color, color, onClick = onPick), contentAlignment = Alignment.Center) { if (glyph != null) CupertinoIcon(glyph, 13.dp, AureaColors.Text) }
