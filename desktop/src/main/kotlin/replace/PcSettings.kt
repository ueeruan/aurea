package com.aurea.aurea.home

import android.text.format.Formatter
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.viewmodel.compose.viewModel
import com.aurea.aurea.R
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.engine.ProxyMode
import com.aurea.aurea.state.AppStorage
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectFile
import com.aurea.aurea.state.Screen
import com.aurea.aurea.state.StorageClean
import com.aurea.aurea.state.StorageLine
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.i18n.AppLanguage
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaPalette
import com.aurea.aurea.ui.theme.AureaTheme
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.pc.PcApp
import com.aurea.pc.PcFileDialogs
import com.aurea.pc.PcIntents
import com.aurea.pc.PcPaths
import com.aurea.pc.PcPerf
import com.aurea.pc.PcShortcuts
import java.io.File

/** As CONFIGURAÇÕES do Aurea PC: uma janela de categorias, aberta de qualquer tela (Ctrl+,). */
object PcSettings {
    var open by mutableStateOf(false)
    internal var page by mutableStateOf(Page.General)

    internal enum class Page(val label: Int, val glyph: Char) {
        General(R.string.settings_group_general, CupertinoGlyph.Gear),
        Look(R.string.settings_group_theme, CupertinoGlyph.CircleLefthalfFill),
        Speed(R.string.settings_group_device, CupertinoGlyph.Speedometer),
        Projects(R.string.pc_set_projects, CupertinoGlyph.RectangleStack),
        Files(R.string.pc_set_files, CupertinoGlyph.Folder),
        Keys(R.string.pc_shortcuts, CupertinoGlyph.SquareGrid2x2),
        Help(R.string.om_drawer_support, CupertinoGlyph.QuestionCircle),
    }
}

@Composable
fun PcSettingsHost(store: EditorStore) {
    if (!PcSettings.open) return
    AureaTheme {
        val vm: HomeViewModel = viewModel()
        androidx.compose.ui.backhandler.BackHandler { PcSettings.open = false }
        val shape = RoundedCornerShape(16.dp)
        Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.55f)).pointerInput(Unit) {
            // Clique fora fecha; nada atravessa para a tela de trás.
            awaitPointerEventScope {
                while (true) {
                    val ev = awaitPointerEvent()
                    if (ev.type == PointerEventType.Press && ev.changes.none { it.isConsumed }) PcSettings.open = false
                    ev.changes.forEach { it.consume() }
                }
            }
        }, contentAlignment = Alignment.Center) {
            Row(Modifier.size(1040.dp, 700.dp).clip(shape).background(AureaColors.EditorPanel).border(1.dp, AureaColors.Hairline, shape).pointerInput(Unit) {
                awaitPointerEventScope { while (true) awaitPointerEvent().let { ev -> if (ev.type == PointerEventType.Press) ev.changes.forEach { it.consume() } } }
            }) {
                Column(Modifier.width(230.dp).fillMaxHeight().background(AureaColors.Background).padding(14.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                    PcText(stringResource(R.string.pc_settings), 18f, weight = FontWeight.Bold, modifier = Modifier.padding(start = 10.dp, top = 8.dp, bottom = 16.dp))
                    PcSettings.Page.entries.forEach { p -> NavItem(p.glyph, stringResource(p.label), PcSettings.page == p) { PcSettings.page = p } }
                }
                Column(Modifier.weight(1f).fillMaxHeight()) {
                    Row(Modifier.padding(start = 28.dp, end = 14.dp, top = 14.dp), verticalAlignment = Alignment.CenterVertically) {
                        PcText(stringResource(PcSettings.page.label), 18f, weight = FontWeight.Bold, modifier = Modifier.weight(1f))
                        PcClose(Modifier) { PcSettings.open = false }
                    }
                    key(PcSettings.page) {
                        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(start = 28.dp, end = 28.dp, top = 6.dp, bottom = 28.dp)) {
                            when (PcSettings.page) {
                                PcSettings.Page.General -> General(store)
                                PcSettings.Page.Look -> Look(vm)
                                PcSettings.Page.Speed -> Speed(store, vm)
                                PcSettings.Page.Projects -> Projects(vm)
                                PcSettings.Page.Files -> Files(store)
                                PcSettings.Page.Keys -> PcShortcuts.KeyList(2)
                                PcSettings.Page.Help -> Help(store)
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun General(store: EditorStore) {
    val context = LocalContext.current
    var menu by remember { mutableStateOf(false) }
    var keyDialog by remember { mutableStateOf(false) }
    val current = AppLanguage.current(context)
    val system = stringResource(R.string.settings_language_system)
    PcRow(stringResource(R.string.settings_language)) {
        Box {
            PcButton(if (current == AppLanguage.SYSTEM) system else current.display, glyph = CupertinoGlyph.ChevronDown) { menu = true }
            AnchoredMenu(menu, { menu = false }, AppLanguage.entries.map { lang ->
                MenuEntry.Item(if (lang == AppLanguage.SYSTEM) system else lang.display, selected = lang == current) {
                    if (lang != current) { AppLanguage.select(context, lang); PcApp.recreate() }
                }
            }, width = 220.dp, alignEnd = true)
        }
    }
    PcRow(stringResource(R.string.pc_set_scale), stringResource(R.string.pc_set_scale_note)) {
        PcSegments(listOf(0.8f to "80%", 0.9f to "90%", 1f to "100%", 1.1f to "110%", 1.25f to "125%"), PcPerf.uiScale, onPick = PcPerf::changeScale)
    }
    PcRow(stringResource(R.string.pc_set_captions), stringResource(R.string.settings_groq_note)) {
        PcButton(stringResource(if (store.captions.hasGroqKey) R.string.pc_set_change else R.string.pc_set_add)) { keyDialog = true }
    }
    if (keyDialog) GroqKeyDialog(store) { keyDialog = false }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun Look(vm: HomeViewModel) {
    PcText(stringResource(R.string.settings_theme_note), 12.5f, AureaColors.Muted, maxLines = 2, modifier = Modifier.padding(bottom = 14.dp))
    FlowRow(horizontalArrangement = Arrangement.spacedBy(14.dp), verticalArrangement = Arrangement.spacedBy(14.dp), maxItemsInEachRow = 4) {
        AureaPalette.all.forEach { p ->
            val on = p.id == AureaColors.palette.id
            Column(Modifier.width(168.dp).semantics { selected = on }.border(2.dp, if (on) AureaColors.Accent else Color.Transparent, RoundedCornerShape(12.dp))
                .pcClick(12.dp, AureaColors.EditorPanelHigh, AureaColors.EditorRowPill) { vm.changeTheme(p.id) }.padding(8.dp)) {
                // O editor em miniatura, com as cores do tema.
                Column(Modifier.fillMaxWidth().height(88.dp).clip(RoundedCornerShape(7.dp)).background(p.background).padding(9.dp), verticalArrangement = Arrangement.spacedBy(5.dp)) {
                    Box(Modifier.fillMaxWidth().weight(1f).background(Color.White.copy(alpha = 0.07f), RoundedCornerShape(4.dp)), contentAlignment = Alignment.Center) {
                        Box(Modifier.size(13.dp).background(p.accent, CircleShape))
                    }
                    Box(Modifier.fillMaxWidth(0.78f).height(8.dp).background(p.accent, RoundedCornerShape(3.dp)))
                    Box(Modifier.padding(start = 26.dp).fillMaxWidth(0.6f).height(8.dp).background(p.accent.copy(alpha = 0.45f), RoundedCornerShape(3.dp)))
                }
                PcText(themeName(p.id), 12.5f, weight = if (on) FontWeight.SemiBold else FontWeight.Normal, modifier = Modifier.padding(start = 3.dp, top = 8.dp, bottom = 1.dp))
            }
        }
    }
}

@Composable
private fun Speed(store: EditorStore, vm: HomeViewModel) {
    val light = PcPerf.light
    PcRow(stringResource(R.string.pc_set_mode), stringResource(R.string.pc_set_mode_note)) {
        PcSegments(listOf(PcPerf.Mode.Auto to stringResource(R.string.proxy_mode_auto), PcPerf.Mode.Light to stringResource(R.string.pc_set_mode_light),
            PcPerf.Mode.Full to stringResource(R.string.pc_set_mode_full)), PcPerf.mode, onPick = PcPerf::change)
    }
    val hardware = listOfNotNull(PcPerf.gpu.ifBlank { null }, stringResource(R.string.app_device_cores, PcPerf.cores), "${(PcPerf.ramBytes + (1L shl 29)) shr 30} GB").joinToString("  ·  ")
    PcRow(stringResource(R.string.pc_set_this_pc), hardware) {
        if (light != PcPerf.active) PcButton(stringResource(R.string.pc_set_restart), primary = true) { PcApp.restart() }
        else PcText(stringResource(if (light) R.string.pc_set_now_light else R.string.pc_set_now_full), 12.5f, AureaColors.Accent, FontWeight.SemiBold)
    }
    PcRow(stringResource(R.string.om_drawer_light_preview), stringResource(R.string.om_drawer_light_preview_note)) { AureaSwitch(vm.lightPreview, vm::changeLightPreview) }
    PcRow(stringResource(R.string.settings_effect_previews), stringResource(R.string.settings_effect_previews_note)) {
        AureaSwitch(store.effectPrefs.previewsEnabled, store.effectPrefs::updatePreviewsEnabled)
    }
    PcRow(stringResource(R.string.proxy_settings_title), stringResource(R.string.proxy_settings_note)) {
        PcSegments(listOf(ProxyMode.AUTOMATIC to stringResource(R.string.proxy_mode_auto), ProxyMode.ALWAYS to stringResource(R.string.proxy_mode_always),
            ProxyMode.OFF to stringResource(R.string.proxy_mode_off)), store.proxies.mode, onPick = store.proxies::select)
    }
}

@Composable
private fun Projects(vm: HomeViewModel) {
    PcText(stringResource(R.string.pc_set_projects_note), 12.5f, AureaColors.Muted, maxLines = 2)
    Row(Modifier.fillMaxWidth().height(140.dp).padding(vertical = 14.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        ProjectPresets.aspects.forEach { a -> FormatTile(a.ratio, a.label, stringResource(a.hint), Modifier.weight(1f), vm.defaultAspectKey == a.key) { vm.changeDefaultAspect(a.key) } }
    }
    PcRow(stringResource(R.string.settings_resolution)) {
        PcSegments(ProjectPresets.resolutions.map { it to if (it == 2160) "4K" else "${it}p" }, vm.defaultResolution, onPick = vm::changeDefaultResolution)
    }
    PcRow(stringResource(R.string.settings_fps)) { PcSegments(ProjectPresets.fpsOptions.map { it to "$it" }, vm.defaultFps, onPick = vm::changeDefaultFps) }
}

@Composable
private fun Files(store: EditorStore) {
    val context = LocalContext.current
    var confirm by remember { mutableStateOf<StorageLine?>(null) }
    fun size(bytes: Long) = Formatter.formatShortFileSize(context, bytes)
    val home = store.screen == Screen.Home
    val folder = stringResource(R.string.pc_set_open_folder)
    val projects = remember { File(PcPaths.files, "projetos") }
    LaunchedEffect(Unit) { store.refreshStorage() }
    PcRow(stringResource(R.string.pc_set_exports), PcPaths.videos.path) { PcButton(folder) { PcIntents.openFile(PcPaths.videos) } }
    PcRow(stringResource(R.string.home_tab_projects), projects.path) { PcButton(folder) { PcIntents.openFile(projects.apply { mkdirs() }) } }
    // Com um projeto aberto a cópia sairia sem o que ainda não foi salvo.
    PcRow(stringResource(R.string.pc_set_backup), stringResource(R.string.pc_set_backup_note)) {
        PcButton(stringResource(R.string.pc_set_backup_save), enabled = home) {
            PcFileDialogs.save("Aurea.${ProjectFile.BACKUP_EXTENSION}", "application/octet-stream") { uri -> if (uri != null) { PcSettings.open = false; store.exportProjectBackup(uri) } }
        }
        PcButton(stringResource(R.string.pc_set_backup_restore), enabled = home) {
            PcFileDialogs.open(null, multiple = false) { uris -> uris.firstOrNull()?.let { PcSettings.open = false; store.restoreProjectBackup(it) } }
        }
    }
    PcSection(stringResource(R.string.storage_title))
    val lines = store.storageLines
    if (lines == null) PcText(stringResource(R.string.storage_measuring), 13f, AureaColors.Muted, modifier = Modifier.padding(vertical = 14.dp))
    lines?.forEach { line ->
        PcRow(line.title, line.detail) {
            PcText(size(line.bytes), 13f, AureaColors.Muted)
            if (line.clean != StorageClean.NONE) PcButton(stringResource(R.string.storage_clean), danger = line.clean == StorageClean.CONFIRM, enabled = line.bytes > 0) {
                if (line.clean == StorageClean.CONFIRM) confirm = line else store.cleanStorage(line.id)
            }
        }
    }
    PcRow(stringResource(R.string.settings_clear_recents), stringResource(R.string.settings_clear_recents_note)) {
        PcButton(stringResource(R.string.storage_clean)) { store.effectPrefs.clearRecents(); store.showToast(context.getString(R.string.settings_recents_cleared)) }
    }
    confirm?.let { line ->
        val orphans = line.id == AppStorage.ORPHAN_MEDIA
        AureaAlert(
            title = stringResource(if (orphans) R.string.storage_confirm_orphans_title else R.string.storage_confirm_exports_title),
            message = if (orphans) stringResource(R.string.storage_confirm_orphans_message, line.files, size(line.bytes)) else stringResource(R.string.storage_confirm_exports_message, size(line.bytes)),
            confirmLabel = stringResource(R.string.common_delete), destructive = true, onConfirm = { store.cleanStorage(line.id) }, onDismiss = { confirm = null },
        )
    }
}

@Composable
private fun Help(store: EditorStore) {
    val context = LocalContext.current
    val conta: ContaViewModel = viewModel()
    val version = remember { readVersion(context) }
    var sheet by remember { mutableStateOf("") }
    val close = { sheet = "" }
    val open = stringResource(R.string.pc_home_open_project)
    PcRow(stringResource(R.string.report_title)) { PcButton(open) { sheet = "report" } }
    PcRow("Discord") { PcButton(open) { PcIntents.browse("https://discord.gg/YGjRf7FrUA") } }
    PcRow(stringResource(R.string.settings_plugin_guide), stringResource(R.string.settings_plugin_guide_note)) { PcButton(open) { sheet = "plugins" } }
    PcRow(stringResource(R.string.settings_stress), stringResource(R.string.pc_set_stress_note)) { PcButton(open) { sheet = "stress" } }
    PcRow(stringResource(R.string.social_title)) {
        CreatorProfiles.forEach { (label, url, _) -> PcButton(label) { PcIntents.browse(url) } }
    }
    PcRow(stringResource(R.string.licenses_oss_title)) { PcButton(open) { sheet = "licenses" } }
    PcRow(stringResource(R.string.settings_privacy_policy)) { PcButton(open) { PcIntents.browse(PRIVACY_POLICY_URL) } }
    Spacer(Modifier.height(18.dp))
    PcText("Aurea PC ${version.name} (${version.build})  ·  ${stringResource(R.string.settings_made_by)}", 12f, AureaColors.Muted)
    when (sheet) {
        "report" -> ReportProblemSheet(sessao = { conta.sessao() }, onResult = { store.showToast(it) }, close)
        "plugins" -> PluginGuideDialog(close)
        "stress" -> com.aurea.aurea.diagnostics.StressSheet(store, version.name to version.build, close)
        "licenses" -> LicensesScreen(close)
    }
}
