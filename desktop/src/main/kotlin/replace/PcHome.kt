package com.aurea.aurea.home

import android.net.Uri
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.hoverable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsHoveredAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.isShiftPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.isCtrlPressed
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.isShiftPressed
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.onClick
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.lifecycle.viewmodel.compose.viewModel
import com.aurea.aurea.R
import com.aurea.aurea.conta.ContaEstado
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.editor.PcBin
import com.aurea.aurea.editor.PcDropTarget
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectEntry
import com.aurea.aurea.state.ProjectFile
import com.aurea.aurea.state.Screen
import com.aurea.aurea.state.UI_MODE_EDIT
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.pc.PcApp
import com.aurea.pc.PcFileDialogs
import com.aurea.pc.PcIntents
import com.aurea.pc.PcShortcuts
import java.io.File
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import kotlin.math.sqrt
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

internal enum class PcPage { Projects, Community, Mural, Profile, Plugins }

/**
 * A TELA INICIAL do Aurea PC (a do celular é a HomeScreen): menu fixo à
 * esquerda; à direita, começar por um formato, continuar o último e a grade de
 * projetos, que se usa como uma pasta do Windows (clique seleciona, duplo
 * clique abre, Ctrl e Shift somam, botão direito, setas, F2, Delete).
 * Arquivos soltos em qualquer lugar abrem ou viram um projeto.
 */
object PcHome {
    internal var page by mutableStateOf(PcPage.Projects)
    internal var onKey: ((KeyEvent) -> Boolean)? = null

    fun install() { com.aurea.aurea.ui.platform.PlatformFeatures.homeScreen = { PcHomeScreen(it) } }
    fun key(e: KeyEvent): Boolean = e.type == KeyEventType.KeyDown && onKey?.invoke(e) == true

    private val PROJECT = setOf("aurea", ProjectFile.EXTENSION, "aureapkg")
    private val AE = setOf("aep", "aet", "zip", "rar")
    private val AUDIO = setOf("mp3", "wav", "m4a", "aac", "ogg", "opus", "flac", "wma")

    /** Abre cada arquivo pelo que ele é: projeto, cópia de segurança, projeto do After ou mídia. */
    internal fun open(store: EditorStore, vm: HomeViewModel, uris: List<Uri>) {
        val first = uris.firstOrNull() ?: return
        fun ext(u: Uri) = u.path.orEmpty().substringAfterLast('.', "").lowercase()
        when (ext(first)) {
            ProjectFile.BACKUP_EXTENSION -> vm.afterEngine(store) { store.restoreProjectBackup(first) }
            in PROJECT -> vm.afterEngine(store) { store.importProjectFile(first) }
            in AE -> vm.afterEngine(store) { store.importHomeAeProject(first) }
            else -> {
                // Só música: um projeto no formato padrão recebe tudo.
                val picture = uris.firstOrNull { ext(it) !in AUDIO }
                if (picture != null) vm.createFromMedia(store, picture)
                else quick(store, vm, ProjectPresets.aspectByKey(vm.defaultAspectKey), first.lastPathSegment.orEmpty().substringBeforeLast('.'))
                val rest = uris - setOfNotNull(picture)
                if (rest.isNotEmpty()) PcApp.scope.launch {
                    val path = withTimeoutOrNull(90_000) {
                        snapshotFlow { store.project.path.takeIf { store.screen == Screen.Editor && !store.projectOperationBusy } }.first { it != null }
                    } ?: return@launch
                    PcBin.load(store, path)
                    if (picture == null) PcBin.place(store, rest, 0) else PcBin.add(rest)
                }
            }
        }
    }

    /** Um clique no formato: nasce com a resolução e a taxa das Configurações. */
    internal fun quick(store: EditorStore, vm: HomeViewModel, aspect: AspectOption, title: String) {
        val frame = frameFor(aspect.ratio, vm.defaultResolution)
        vm.afterEngine(store) {
            store.newProject(frame.width and 1.inv(), frame.height and 1.inv(), vm.defaultFps.toDouble(), title, null, UI_MODE_EDIT)
            if (vm.lightPreview) store.setPreviewScale(false, 1, 2)
        }
    }
}

@Composable
internal fun PcHomeScreen(store: EditorStore) {
    val vm: HomeViewModel = viewModel()
    val conta: ContaViewModel = viewModel()
    val dialogs = remember { ProjectDialogState() }
    var creating by remember { mutableStateOf(false) }
    var account by remember { mutableStateOf(false) }
    var recovery by remember { mutableStateOf<String?>(null) }
    var logout by remember { mutableStateOf(false) }
    var deleteAccount by remember { mutableStateOf(false) }
    LaunchedEffect(conta.logado) { if (conta.logado) account = false }
    val signIn = { recovery = null; conta.entrando = true; account = true }
    val openFiles: () -> Unit = { PcFileDialogs.open(null, multiple = true) { PcHome.open(store, vm, it) } }
    val open: (ProjectEntry) -> Unit = { e ->
        vm.afterEngine(store) {
            store.openProject(e.path)
            if (vm.lightPreview) store.setPreviewScale(false, 1, 2)
        }
    }
    val template = stringResource(R.string.project_new, 0)
    val context = androidx.compose.ui.platform.LocalContext.current
    val suggested = remember(store.projects, template) { suggestedProjectName(store.projects.map { it.title }) { context.getString(R.string.project_new, it) } }
    val plugins = com.aurea.aurea.effects.pluginHomeTabLabel(store)
    val keys = remember { PcGridKeys() }
    DisposableEffect(Unit) {
        val handler: (KeyEvent) -> Boolean = h@{ e ->
            if (dialogs.current != null || creating || account || logout || deleteAccount) return@h false
            when {
                e.isCtrlPressed && e.key == Key.N -> creating = true
                e.isCtrlPressed && (e.key == Key.O || e.key == Key.I) -> openFiles()
                PcHome.page == PcPage.Projects -> return@h keys.handle?.invoke(e) == true
                else -> return@h false
            }
            true
        }
        PcHome.onKey = handler
        onDispose { if (PcHome.onKey === handler) PcHome.onKey = null }
    }

    PcDropTarget(store, Modifier.fillMaxSize(), onFiles = { uris, _ -> PcHome.open(store, vm, uris) }) {
        Row(Modifier.fillMaxSize().background(AureaColors.Background)) {
            // --- Menu -----------------------------------------------------------------------
            Column(Modifier.width(236.dp).fillMaxHeight().background(AureaColors.EditorPanel).padding(14.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
                Row(Modifier.padding(start = 6.dp, top = 6.dp, bottom = 18.dp), verticalAlignment = Alignment.CenterVertically) {
                    AureaLogo(30.dp)
                    Spacer(Modifier.width(11.dp))
                    PcText("Aurea", 19f, weight = FontWeight.Bold)
                }
                PcButton(stringResource(R.string.home_new_project), Modifier.fillMaxWidth(), CupertinoGlyph.Plus, "Ctrl+N", primary = true, height = 42.dp) { creating = true }
                Spacer(Modifier.height(5.dp))
                PcButton(stringResource(R.string.pc_home_open), Modifier.fillMaxWidth(), CupertinoGlyph.Folder, "Ctrl+O", height = 42.dp, onClick = openFiles)
                Spacer(Modifier.height(18.dp))
                NavItem(CupertinoGlyph.SquareGrid2x2, stringResource(R.string.home_tab_projects), PcHome.page == PcPage.Projects) { PcHome.page = PcPage.Projects }
                NavItem(CupertinoGlyph.Person3, stringResource(R.string.social_community), PcHome.page == PcPage.Community) { PcHome.page = PcPage.Community }
                NavItem(CupertinoGlyph.Star, stringResource(R.string.mural_title), PcHome.page == PcPage.Mural) { PcHome.page = PcPage.Mural }
                plugins?.let { (label, glyph) -> NavItem(glyph, label, PcHome.page == PcPage.Plugins) { PcHome.page = PcPage.Plugins } }
                NavItem(CupertinoGlyph.Bolt, stringResource(R.string.hyper_title), false) { store.openHyper() }
                NavItem(CupertinoGlyph.Sparkles, stringResource(R.string.mcp_title), false) { com.aurea.aurea.mcp.AureaMcp.deepLinkOpen = true }
                Spacer(Modifier.weight(1f))
                NavItem(CupertinoGlyph.QuestionCircle, stringResource(R.string.pc_shortcuts), false, "F1") { PcShortcuts.helpOpen = true }
                NavItem(CupertinoGlyph.Gear, stringResource(R.string.pc_settings), false, "Ctrl+,") { PcSettings.open = true }
                Box(Modifier.padding(vertical = 8.dp).fillMaxWidth().height(1.dp).background(AureaColors.EditorBarLine))
                val email = (conta.estado as? ContaEstado.Dentro)?.email
                var menu by remember { mutableStateOf(false) }
                Box {
                    NavItem(CupertinoGlyph.PersonCropCircle, email ?: stringResource(R.string.pc_home_sign_in), PcHome.page == PcPage.Profile) { if (email == null) signIn() else menu = true }
                    if (email != null) AnchoredMenu(menu, { menu = false }, listOf(
                        MenuEntry.Item(stringResource(R.string.social_profile), CupertinoGlyph.PersonCropCircle) { PcHome.page = PcPage.Profile },
                        MenuEntry.Item(stringResource(R.string.conta_reset_new), CupertinoGlyph.Lock) { conta.erro = null; recovery = email; account = true },
                        MenuEntry.Item(stringResource(R.string.conta_sair), CupertinoGlyph.ArrowUturnLeft) { logout = true },
                        MenuEntry.Item(stringResource(R.string.conta_excluir), CupertinoGlyph.Trash, destructive = true) { deleteAccount = true },
                    ), width = 236.dp)
                }
            }
            // --- Página ---------------------------------------------------------------------
            Column(Modifier.weight(1f).fillMaxHeight()) {
                LiveNoticeBanners(vm.notices, banners = true)
                com.aurea.aurea.config.AppConfigBanner()
                Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.TopCenter) {
                    val reading = Modifier.widthIn(max = 1080.dp).fillMaxSize()
                    when (PcHome.page) {
                        PcPage.Projects -> PcProjects(store, vm, dialogs, keys, suggested, open, onCustom = { creating = true })
                        PcPage.Community -> if (!conta.logado) Column(reading, Arrangement.Center, Alignment.CenterHorizontally) {
                            PcText(stringResource(R.string.pc_home_community), 14f, AureaColors.Muted, maxLines = 2)
                            Spacer(Modifier.height(16.dp))
                            PcButton(stringResource(R.string.pc_home_sign_in), primary = true, onClick = signIn)
                        } else Box(reading) { com.aurea.aurea.community.CommunityScreen(store, conta, false, onSignIn = signIn) }
                        PcPage.Mural -> Box(reading) { com.aurea.aurea.community.MuralScreen(store, conta) { PcHome.page = PcPage.Projects } }
                        PcPage.Profile -> Box(reading) { com.aurea.aurea.community.CommunityScreen(store, conta, true) }
                        PcPage.Plugins -> Box(reading) { com.aurea.aurea.effects.PluginHomeTab(store) }
                    }
                }
            }
        }
    }

    ProjectDialogs(store, vm, store.projects, dialogs, open)
    if (creating) PcNewProject(store, vm, suggested) { creating = false }
    if (account) Dialog({ account = false }, DialogProperties(usePlatformDefaultWidth = false)) {
        androidx.activity.compose.BackHandler { account = false }
        Box(Modifier.size(520.dp, 760.dp).clip(RoundedCornerShape(16.dp)).background(AureaColors.Background).border(1.dp, AureaColors.Hairline, RoundedCornerShape(16.dp))) {
            com.aurea.aurea.conta.ContaScreen(conta, recovery) { account = false }
            PcClose(Modifier.align(Alignment.TopEnd).padding(10.dp)) { account = false }
        }
    }
    store.quarantinePrompt?.let { QuarantineDialog(store, it) }
    if (logout) AureaAlert(title = stringResource(R.string.conta_sair), message = stringResource(R.string.conta_sair_mensagem), confirmLabel = stringResource(R.string.conta_sair),
        destructive = true, onConfirm = { logout = false; conta.sair() }, onDismiss = { logout = false })
    if (deleteAccount) AureaAlert(title = stringResource(R.string.conta_excluir), message = stringResource(R.string.conta_excluir_mensagem), confirmLabel = stringResource(R.string.conta_excluir),
        destructive = true, onConfirm = {
            deleteAccount = false
            conta.excluirConta { ok -> store.showToast(context.getString(if (ok) R.string.conta_excluida else R.string.conta_excluir_falhou)) }
        }, onDismiss = { deleteAccount = false })
    val waits = listOf(stringResource(R.string.project_backup_saving), stringResource(R.string.project_backup_restoring), stringResource(R.string.ae_importing))
    store.busyMessage?.takeIf { it in waits }?.let { message ->
        Dialog({}, DialogProperties(dismissOnBackPress = false, dismissOnClickOutside = false)) {
            Row(Modifier.clip(RoundedCornerShape(14.dp)).background(AureaColors.EditorPanel).padding(24.dp), verticalAlignment = Alignment.CenterVertically) {
                CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.dp)
                Spacer(Modifier.width(14.dp))
                PcText(message, 13.5f, maxLines = 3)
            }
        }
    }
}

@Composable
internal fun PcClose(modifier: Modifier, onClick: () -> Unit) {
    val label = stringResource(R.string.pc_close)
    Box(modifier.size(34.dp).semantics { contentDescription = label }.pcClick(onClick = onClick), contentAlignment = Alignment.Center) { CupertinoIcon(CupertinoGlyph.Xmark, 14.dp, AureaColors.Text) }
}

@Composable
internal fun NavItem(glyph: Char, label: String, on: Boolean, keys: String? = null, onClick: () -> Unit) =
    Row(Modifier.fillMaxWidth().height(38.dp).semantics { selected = on }.pcClick(9.dp, if (on) AureaColors.AccentDim else Color.Transparent, if (on) AureaColors.AccentDim else AureaColors.EditorRowPill, onClick = onClick)
        .padding(horizontal = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        val ink = if (on) AureaColors.Accent else AureaColors.Text
        CupertinoIcon(glyph, 17.dp, ink)
        Spacer(Modifier.width(12.dp))
        PcText(label, 13.5f, ink, FontWeight.Medium, Modifier.weight(1f))
        if (keys != null) PcText(keys, 11f, AureaColors.Muted)
    }

/** As teclas da grade, entregues pela janela quando nenhum campo as quer. */
internal class PcGridKeys { var handle: ((KeyEvent) -> Boolean)? = null }

@Composable
private fun PcProjects(store: EditorStore, vm: HomeViewModel, dialogs: ProjectDialogState, keys: PcGridKeys, suggested: String, open: (ProjectEntry) -> Unit, onCustom: () -> Unit) {
    val all = store.projects
    val sort = vm.sort
    val shown = remember(all, sort, vm.query) { arrangeProjects(all, sort, vm.query) }
    val list by rememberUpdatedState(shown)
    LaunchedEffect(all) { vm.pruneSelection(all) }
    val search = remember { FocusRequester() }
    val focus = LocalFocusManager.current
    val grid = rememberLazyGridState()
    var anchor by remember { mutableStateOf<String?>(null) }
    var menu by remember { mutableStateOf<Pair<String, Offset>?>(null) }
    val locale = LocalConfiguration.current.locales[0]
    val dates = remember(locale) { DateTimeFormatter.ofLocalizedDateTime(FormatStyle.MEDIUM, FormatStyle.SHORT).withLocale(locale).withZone(ZoneId.systemDefault()) }

    fun chosen() = list.filter { it.path in vm.selection }
    fun remove() = chosen().let { if (it.size == 1) dialogs.current = ProjectDialog.ConfirmDelete(it[0]) else if (it.isNotEmpty()) dialogs.current = ProjectDialog.BatchDelete(vm.selection) }
    fun pick(e: ProjectEntry, ctrl: Boolean, shift: Boolean) {
        focus.clearFocus()
        val from = list.indexOfFirst { it.path == anchor }
        val to = list.indexOfFirst { it.path == e.path }
        if (shift && from >= 0) vm.selectAll(list.subList(minOf(from, to), maxOf(from, to) + 1).map { it.path })
        else { if (ctrl) vm.toggle(e.path) else vm.selectAll(listOf(e.path)); anchor = e.path }
    }

    BoxWithConstraints(Modifier.fillMaxSize()) {
        val columns = ((maxWidth.value - 64f + 16f) / (226f + 16f)).toInt().coerceIn(2, 10)
        val cols by rememberUpdatedState(columns)
        val roomy = maxWidth >= 980.dp
        DisposableEffect(Unit) {
            keys.handle = h@{ e ->
                val now = list.indexOfFirst { it.path == anchor }
                fun go(index: Int) {
                    val to = index.coerceIn(0, (list.size - 1).coerceAtLeast(0))
                    val next = list.getOrNull(to) ?: return
                    vm.selectAll(if (e.isShiftPressed) vm.selection + next.path else setOf(next.path))
                    anchor = next.path
                    val seen = grid.layoutInfo.visibleItemsInfo.any { it.key == next.path && it.offset.y >= 0 && it.offset.y + it.size.height <= grid.layoutInfo.viewportEndOffset }
                    if (!seen) PcApp.scope.launch { grid.scrollToItem(if (to < cols) 0 else to + 1) }
                }
                when {
                    e.isCtrlPressed && e.key == Key.F -> search.requestFocus()
                    e.isCtrlPressed && e.key == Key.A -> vm.selectAll(list.map { it.path })
                    e.isCtrlPressed && e.key == Key.D -> chosen().forEach { store.duplicateProject(it.path) }
                    e.isCtrlPressed -> return@h false
                    e.key == Key.DirectionRight -> go(now + 1)
                    e.key == Key.DirectionLeft -> go(now - 1)
                    e.key == Key.DirectionDown -> go(if (now < 0) 0 else if (now + cols < list.size) now + cols else now)
                    e.key == Key.DirectionUp -> go(if (now - cols >= 0) now - cols else now)
                    e.key == Key.Enter || e.key == Key.NumPadEnter -> chosen().firstOrNull()?.let(open)
                    e.key == Key.F2 -> chosen().singleOrNull()?.let { dialogs.current = ProjectDialog.Rename(it) }
                    e.key == Key.Delete -> remove()
                    else -> return@h false
                }
                true
            }
            onDispose { keys.handle = null }
        }
        LazyVerticalGrid(GridCells.Fixed(columns), Modifier.fillMaxSize().pointerInput(Unit) {
            // Clique no vazio solta a seleção, como numa pasta.
            awaitPointerEventScope {
                while (true) {
                    val ev = awaitPointerEvent()
                    if (ev.type == PointerEventType.Press && ev.changes.none { it.isConsumed }) { focus.clearFocus(); vm.clearSelection() }
                }
            }
        }, grid, PaddingValues(start = 32.dp, end = 32.dp, top = 28.dp, bottom = 76.dp), horizontalArrangement = Arrangement.spacedBy(16.dp), verticalArrangement = Arrangement.spacedBy(18.dp)) {
            item(key = "topo", span = { GridItemSpan(maxLineSpan) }) {
                Column {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                        StartCard(store, vm, suggested, Modifier.weight(1f), onCustom)
                        val last = all.firstOrNull()
                        if (last != null && roomy) ContinueCard(last, vm, dates, Modifier.weight(0.82f)) { open(last) }
                    }
                    Row(Modifier.fillMaxWidth().padding(top = 30.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                        PcText(stringResource(R.string.home_tab_projects), 20f, weight = FontWeight.Bold)
                        PcText("${all.size}", 14f, AureaColors.Muted)
                        Spacer(Modifier.weight(1f))
                        PcField(vm.query, { vm.query = it }, stringResource(R.string.pc_home_search), Modifier.width(250.dp), CupertinoGlyph.Search, search)
                        PcSegments(ProjectSort.entries.map { it to stringResource(it.label) }, sort, onPick = vm::changeSort)
                    }
                }
            }
            if (store.projectsLoaded && shown.isEmpty()) item(key = "vazio", span = { GridItemSpan(maxLineSpan) }) {
                Box(Modifier.fillMaxWidth().height(220.dp), contentAlignment = Alignment.Center) {
                    PcText(stringResource(if (all.isEmpty()) R.string.pc_home_empty else R.string.pc_home_no_match), 14f, AureaColors.Muted, maxLines = 3)
                }
            }
            items(shown, key = { it.path }) { e ->
                ProjectTile(e, vm, dates, e.path in vm.selection, onPick = { ctrl, shift -> pick(e, ctrl, shift) }, onOpen = { open(e) },
                    onMenu = { at -> if (e.path !in vm.selection) pick(e, false, false); menu = e.path to at }) {
                    val many = vm.selection.size > 1
                    menu?.takeIf { it.first == e.path }?.let { (_, at) ->
                        Box(Modifier.offset { IntOffset(at.x.toInt(), at.y.toInt()) }.size(1.dp)) {
                            AnchoredMenu(true, { menu = null }, listOf(
                                MenuEntry.Item(stringResource(R.string.pc_home_open_project), CupertinoGlyph.Play, shortcut = "Enter", enabled = !many) { open(e) },
                                MenuEntry.Item(stringResource(R.string.common_rename), CupertinoGlyph.Pencil, shortcut = "F2", enabled = !many) { dialogs.current = ProjectDialog.Rename(e) },
                                MenuEntry.Item(stringResource(R.string.common_duplicate), CupertinoGlyph.PlusSquareOnSquare, shortcut = "Ctrl+D") { chosen().forEach { store.duplicateProject(it.path) } },
                                MenuEntry.Item(stringResource(R.string.pc_home_export_file), CupertinoGlyph.SquareArrowUp, enabled = !many) { dialogs.current = ProjectDialog.ExportFile(e) },
                                MenuEntry.Item(stringResource(R.string.pc_home_reveal), CupertinoGlyph.Folder, enabled = !many) { PcIntents.reveal(File(e.path)) },
                                MenuEntry.Divider,
                                MenuEntry.Item(stringResource(R.string.common_delete), CupertinoGlyph.Trash, shortcut = "Delete", destructive = true) { remove() },
                            ), width = 290.dp)
                        }
                    }
                }
            }
        }
        // Com projetos escolhidos, as ações ficam à mão embaixo.
        if (vm.selection.isNotEmpty()) Row(Modifier.align(Alignment.BottomCenter).padding(18.dp).clip(RoundedCornerShape(13.dp)).background(AureaColors.SurfaceHigh)
            .border(1.dp, AureaColors.Hairline, RoundedCornerShape(13.dp))
            .padding(8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            val one = chosen().singleOrNull()
            PcText(one?.title ?: stringResource(R.string.pc_home_selected, vm.selection.size), 13f, weight = FontWeight.SemiBold, modifier = Modifier.padding(horizontal = 10.dp).widthIn(max = 260.dp))
            if (one != null) {
                PcButton(stringResource(R.string.pc_home_open_project), primary = true) { open(one) }
                PcButton(stringResource(R.string.common_rename)) { dialogs.current = ProjectDialog.Rename(one) }
            }
            PcButton(stringResource(R.string.common_duplicate)) { chosen().forEach { store.duplicateProject(it.path) } }
            PcButton(stringResource(R.string.common_delete), danger = true) { remove() }
        }
    }
}

/** Começar: cada formato desenhado na proporção real; um clique já abre o projeto. */
@Composable
private fun StartCard(store: EditorStore, vm: HomeViewModel, suggested: String, modifier: Modifier, onCustom: () -> Unit) =
    Column(modifier.height(214.dp).clip(RoundedCornerShape(16.dp)).background(AureaColors.EditorPanel).padding(horizontal = 20.dp, vertical = 16.dp)) {
        PcText(stringResource(R.string.pc_home_start), 15f, weight = FontWeight.SemiBold)
        PcText(stringResource(R.string.pc_home_start_hint), 12.5f, AureaColors.Muted)
        Row(Modifier.fillMaxWidth().weight(1f).padding(top = 10.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ProjectPresets.aspects.forEach { a -> FormatTile(a.ratio, a.label, stringResource(a.hint), Modifier.weight(1f)) { PcHome.quick(store, vm, a, suggested) } }
            FormatTile(null, stringResource(R.string.pc_home_custom), "Ctrl+N", Modifier.weight(1f), onClick = onCustom)
        }
    }

@Composable
internal fun FormatTile(ratio: Float?, label: String, hint: String, modifier: Modifier, on: Boolean = false, onClick: () -> Unit) {
    val source = remember { MutableInteractionSource() }
    val over by source.collectIsHoveredAsState()
    val ink = if (over || on) AureaColors.Accent else AureaColors.Muted
    Column(modifier.fillMaxHeight().hoverable(source).semantics { selected = on; contentDescription = "$label, $hint" }
        .pcClick(11.dp, if (on) AureaColors.AccentDim else Color.Transparent, if (on) AureaColors.AccentDim else AureaColors.EditorRowPill, onClick = onClick).padding(vertical = 8.dp),
        horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.weight(1f).fillMaxWidth(), contentAlignment = Alignment.Center) {
            // Mesma área para todos: o que muda é só a forma.
            val w = 42f * sqrt(ratio ?: 1f)
            Box(Modifier.size(w.dp, (w / (ratio ?: 1f)).dp).border(1.6.dp, ink, RoundedCornerShape(5.dp))
                .background(if (over || on) AureaColors.Accent.copy(alpha = 0.16f) else Color.Transparent, RoundedCornerShape(5.dp)), contentAlignment = Alignment.Center) {
                if (ratio == null) CupertinoIcon(CupertinoGlyph.SliderHorizontal3, 18.dp, ink)
            }
        }
        PcText(label, 13f, weight = FontWeight.SemiBold)
        PcText(hint, 10.5f, AureaColors.Muted)
    }
}

/** O último projeto, grande: um clique continua. */
@Composable
private fun ContinueCard(entry: ProjectEntry, vm: HomeViewModel, dates: DateTimeFormatter, modifier: Modifier, onOpen: () -> Unit) =
    Row(modifier.height(214.dp).pcClick(16.dp, AureaColors.EditorPanel, AureaColors.EditorPanelHigh, onClick = onOpen)) {
        Box(Modifier.fillMaxHeight().aspectRatio(16f / 9f).background(Color.Black), contentAlignment = Alignment.Center) { Cover(entry, vm, HERO_DECODE_PX) }
        Column(Modifier.weight(1f).fillMaxHeight().padding(18.dp), verticalArrangement = Arrangement.Center) {
            PcText(stringResource(R.string.pc_home_continue), 12.5f, AureaColors.Muted)
            PcText(entry.title, 17f, weight = FontWeight.SemiBold, maxLines = 2, modifier = Modifier.padding(top = 2.dp, bottom = 6.dp))
            PcText(projectSpec(entry), 12f, AureaColors.Muted, maxLines = 2)
            PcText(dates.format(Instant.ofEpochMilli(entry.modifiedMs)), 12f, AureaColors.Muted)
            Spacer(Modifier.height(14.dp))
            PcButton(stringResource(R.string.pc_home_open_project), primary = true, glyph = CupertinoGlyph.PlayFill, onClick = onOpen)
        }
    }

@Composable
private fun Cover(entry: ProjectEntry, vm: HomeViewModel, px: Int) {
    val image = rememberProjectThumbnail(vm.thumbnails, entry, px)
    if (image != null) Image(image, null, Modifier.fillMaxSize(), contentScale = ContentScale.Fit) else CupertinoIcon(CupertinoGlyph.Film, 26.dp, AureaColors.Disabled)
}

@Composable
private fun ProjectTile(entry: ProjectEntry, vm: HomeViewModel, dates: DateTimeFormatter, on: Boolean, onPick: (ctrl: Boolean, shift: Boolean) -> Unit, onOpen: () -> Unit, onMenu: (Offset) -> Unit, menu: @Composable () -> Unit) {
    val source = remember { MutableInteractionSource() }
    val over by source.collectIsHoveredAsState()
    val pick by rememberUpdatedState(onPick)
    val open by rememberUpdatedState(onOpen)
    val context by rememberUpdatedState(onMenu)
    val shape = RoundedCornerShape(12.dp)
    Box {
        Column(Modifier.hoverable(source).clip(shape).background(if (on) AureaColors.AccentDim else if (over) AureaColors.EditorPanelHigh else AureaColors.EditorPanel)
            .border(1.5.dp, if (on) AureaColors.Accent else Color.Transparent, shape)
            .semantics(mergeDescendants = true) { selected = on; contentDescription = entry.title; onClick { open(); true } }
            .pointerInput(entry.path) {
                var last = 0L
                awaitPointerEventScope {
                    while (true) {
                        val ev = awaitPointerEvent()
                        if (ev.type != PointerEventType.Press || ev.changes.any { it.isConsumed }) continue
                        ev.changes.forEach { it.consume() }
                        val now = System.nanoTime() / 1_000_000
                        val ctrl = ev.keyboardModifiers.isCtrlPressed
                        val shift = ev.keyboardModifiers.isShiftPressed
                        when {
                            ev.buttons.isSecondaryPressed -> context(ev.changes[0].position)
                            now - last < 420 && !ctrl && !shift -> { last = 0; open() }
                            else -> { last = now; pick(ctrl, shift) }
                        }
                    }
                }
            }) {
            Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f).background(Color.Black), contentAlignment = Alignment.Center) {
                Cover(entry, vm, CARD_DECODE_PX)
                formatProjectDuration(entry.durationFrames, entry.fps)?.let {
                    PcText(it, 11f, Color.White, FontWeight.Medium, Modifier.align(Alignment.BottomEnd).padding(7.dp).background(Color.Black.copy(alpha = 0.72f), RoundedCornerShape(5.dp)).padding(horizontal = 6.dp, vertical = 1.dp))
                }
            }
            Column(Modifier.padding(horizontal = 12.dp, vertical = 10.dp)) {
                PcText(entry.title, 13.5f, weight = FontWeight.SemiBold)
                val facts = projectFacts(entry)
                PcText("${facts.aspect}  ·  ${facts.resolution}  ·  ${facts.fps}", 11.5f, AureaColors.Muted)
                PcText(dates.format(Instant.ofEpochMilli(entry.modifiedMs)), 11.5f, AureaColors.Muted)
            }
        }
        menu()
    }
}
