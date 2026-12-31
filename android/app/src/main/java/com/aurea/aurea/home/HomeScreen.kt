package com.aurea.aurea.home

import androidx.compose.ui.draw.drawBehind
import com.aurea.aurea.ui.theme.LocalBoldBall
import com.aurea.aurea.ui.theme.AureaSkin
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.Crossfade
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.DrawerState
import androidx.compose.material3.DrawerValue
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.ModalNavigationDrawer
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import androidx.lifecycle.viewmodel.compose.viewModel
import com.aurea.aurea.R
import com.aurea.aurea.conta.ContaEstado
import com.aurea.aurea.conta.ContaViewModel
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.ProjectEntry
import com.aurea.aurea.state.ProjectFile
import com.aurea.aurea.ui.ds.AureaAlert
import com.aurea.aurea.ui.ds.AureaDialog
import com.aurea.aurea.ui.ds.DialogAction
import com.aurea.aurea.ui.ds.DialogRole
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.*
import kotlinx.coroutines.launch

/**
 * A Home reúne Projetos, Comunidade, criar, Modelos e Perfil no dock de 72 dp
 * (20/12/2026: o Início virou Projetos e a aba Projetos virou Modelos).
 * Selecionando projetos, os controles da seleção substituem as barras.
 *
 * Clara no Omega (D6): pinta só com os papéis claros e os da Home.
 */
/** 1.2.0: telas da gaveta de Ajustes que precisam dela aberta enquanto um seletor do sistema roda. */
internal object HomeDrawerHold {
    var count by androidx.compose.runtime.mutableIntStateOf(0)
}

@Composable
fun HomeScreen(store: EditorStore) {
    val vm: HomeViewModel = viewModel()
    // O mesmo ViewModel da MainActivity (mesmo dono, mesma chave).
    val conta: ContaViewModel = viewModel()
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var confirmLogout by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf(false) }
    var showAccount by rememberSaveable { mutableStateOf(false) }
    var accountRecoveryEmail by rememberSaveable { mutableStateOf<String?>(null) }
    var accountMenu by remember { mutableStateOf(false) }
    LaunchedEffect(conta.logado) { if (conta.logado) showAccount = false }
    val projects = rememberTabListState(vm, HomeViewModel.PROJECTS_TAB)
    var about by rememberSaveable { mutableStateOf(false) }
    var licenses by remember { mutableStateOf(false) }
    var newProject by rememberSaveable { mutableStateOf(false) }
    // 0.3.4 plugins: a aba dos plugins com "home.tab" (fora das abas do HomeViewModel).
    var pluginTab by rememberSaveable { mutableStateOf(false) }
    val pluginTabLabel = com.aurea.aurea.effects.pluginHomeTabLabel(store)
    LaunchedEffect(pluginTabLabel == null) { if (pluginTabLabel == null) pluginTab = false }
    var reportProblem by rememberSaveable { mutableStateOf(false) }
    val dialogs = remember { ProjectDialogState() }
    var drawer by remember { mutableStateOf(DrawerState(DrawerValue.Closed)) }
    // Replace the state so even an in-progress gesture cannot keep its offset on resume.
    // 1.2.0: uma tela da gaveta que abre um seletor do sistema (imagem do tema, importar
    // tema) segura a gaveta aberta: fechar no ON_PAUSE descartava a tela e a resposta.
    LifecycleEventEffect(Lifecycle.Event.ON_PAUSE) { if (HomeDrawerHold.count == 0) drawer = DrawerState(DrawerValue.Closed) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) vm.createFromMedia(store, uri)
    }
    // 1.0.8 Edição automática: um vídeo vira projeto e a folha abre nele (EditorScreen).
    val autoEditPicker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) { store.autoEdit.armForProject(store.projectGeneration + 1); vm.createFromMedia(store, uri) }
    }
    // 1.2.0 Biblioteca de edits: uma música vira projeto 16:9 e a folha dos edits abre nela.
    val musicEditPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) { store.lyricEdits.armForProject(store.projectGeneration + 1); vm.createFromMusic(store, uri) }
    }
    // "Importar arquivo do projeto": qualquer tipo (o .aureaproj não tem MIME
    // registrado); o motor diz se é projeto do Aurea.
    val projectFilePicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) vm.afterEngine(store) { store.importProjectFile(uri) }
    }
    val aeProjectPicker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) vm.afterEngine(store) { store.importHomeAeProject(uri) }
    }
    val backupTarget = rememberLauncherForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri ->
        if (uri != null) vm.afterEngine(store) { store.exportProjectBackup(uri) }
    }
    val backupSource = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) vm.afterEngine(store) { store.restoreProjectBackup(uri) }
    }
    // Omega home · P2-1: "Prévia leve" abre o editor com a prévia em 1/2.
    val openProject: (ProjectEntry) -> Unit = { e ->
        vm.afterEngine(store) {
            store.openProject(e.path)
            if (vm.lightPreview) store.setPreviewScale(false, 1, 2)
        }
    }
    // Modelos: o projeto que o "Usar" importou abre no editor (pelo caminho).
    val openProjectPath: (String) -> Unit = { path ->
        vm.afterEngine(store) {
            store.openProject(path)
            if (vm.lightPreview) store.setPreviewScale(false, 1, 2)
        }
    }
    // Modelos: o autor tocado abre no perfil da Comunidade.
    var pendingProfile by rememberSaveable { mutableStateOf<String?>(null) }
    val selection = vm.selection
    val selecting = selection.isNotEmpty() && vm.tab == HomeViewModel.PROJECTS_TAB
    val drawerState = drawer
    val drawerVisible = drawerState.isOpen || drawerState.targetValue == DrawerValue.Open
    val closeDrawer: () -> Unit = { scope.launch { drawerState.close() } }
    BackHandler(drawerVisible) { closeDrawer() }
    BackHandler(!drawerVisible && selecting) { vm.clearSelection() }
    // 0.3.3 tema: a Home é escura na paleta AUREA; ícones do sistema claros.
    LightSystemBars(false)

    val drawerWidth = minOf(416.dp, LocalConfiguration.current.screenWidthDp.dp * 0.92f)
    ModalNavigationDrawer(
        modifier = Modifier.clipToBounds(),
        drawerState = drawerState,
        scrimColor = if (drawerVisible) AureaColors.HomeCover else Color.Transparent,
        gesturesEnabled = !selecting,
        drawerContent = {
            if (!drawerVisible) {
                // Keep the closed anchor measured at the same width as the visible sheet.
                Spacer(Modifier.width(drawerWidth))
            } else {
                val drawerTitle = stringResource(R.string.home_title_settings)
                ModalDrawerSheet(
                    // O leitor de tela anuncia "Ajustes" ao abrir (P0-3).
                    modifier = Modifier.width(drawerWidth).testTag("home.drawer")
                        .semantics { paneTitle = drawerTitle },
                    drawerShape = RectangleShape,
                    drawerContainerColor = AureaColors.HomeDrawer,
                    drawerContentColor = AureaColors.LightText,
                ) {
                    // F13: a imagem do tema próprio também atrás dos Ajustes (cartões continuam sólidos).
                    Box(Modifier.fillMaxSize()) {
                    AureaBackdropLayer(Modifier.matchParentSize())
                    SettingsDrawer(
                        store = store,
                        vm = vm,
                        onClose = closeDrawer,
                        onImportMedia = {
                            closeDrawer()
                            picker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageAndVideo))
                        },
                        onImportProject = { closeDrawer(); projectFilePicker.launch(arrayOf("*/*")) },
                        onSaveBackup = { closeDrawer(); backupTarget.launch("Aurea.${ProjectFile.BACKUP_EXTENSION}") },
                        onRestoreBackup = { closeDrawer(); backupSource.launch(arrayOf("*/*")) },
                        onHyper = { closeDrawer(); store.openHyper() },
                        onAbout = { closeDrawer(); about = true },
                        onSupport = { closeDrawer(); reportProblem = true },
                        onLicenses = { licenses = true },
                    )
                    }
                }
            }
        },
    ) {
        // F13: num tema próprio com imagem, ela fica atrás da Home (desfocada e
        // escurecida) e as páginas ficam transparentes; sem imagem, nada muda.
        Box(Modifier.fillMaxSize().background(AureaColors.LightBackground)) {
        AureaBackdropLayer(Modifier.matchParentSize())
        Column(
            Modifier
                .fillMaxSize()
                .background(AureaColors.HomePage)
                .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Top + WindowInsetsSides.Horizontal)),
        ) {
            // 20/12/2026: sem o Início (que tinha os avisos no feed), os avisos ficam no topo de todas as abas.
            LiveNoticeBanners(vm.notices, banners = true)
            com.aurea.aurea.config.AppConfigBanner()
            val signedIn = (conta.estado as? ContaEstado.Dentro)?.email
            val communityChrome = !pluginTab && vm.tab == HomeViewModel.COMMUNITY_TAB && !selecting
            fun signIn() {
                accountRecoveryEmail = null
                conta.entrando = true
                showAccount = true
            }
            if (!communityChrome) Crossfade(selecting, animationSpec = tween(300), label = "topo") { picking ->
                if (picking) {
                    HomeSelectionHeader(
                        count = selection.size,
                        onSelectAll = { vm.selectAll(arrangeProjects(store.projects, vm.sort, vm.query).map { it.path }) },
                        onCancel = { vm.clearSelection() },
                    )
                } else {
                    HomeTopBar(
                        onMenu = { scope.launch { drawerState.open() } },
                        onImportAurea = { projectFilePicker.launch(arrayOf("*/*")) },
                        onImportAe = { aeProjectPicker.launch(arrayOf("*/*")) },
                        signedInEmail = signedIn,
                        onAccount = {
                            if (signedIn == null) signIn() else accountMenu = true
                        },
                        accountMenuOpen = accountMenu,
                        onDismissAccountMenu = { accountMenu = false },
                        accountMenu = if (signedIn == null) emptyList() else listOf(
                            MenuEntry.Header(stringResource(R.string.conta_conectado, signedIn), tag = "home.account.email"),
                            MenuEntry.Item(stringResource(R.string.social_profile), glyph = CupertinoGlyph.PersonCropCircle,
                                tag = "home.account.profile") { accountMenu = false; pluginTab = false; vm.selectTab(HomeViewModel.PROFILE_TAB) },
                            MenuEntry.Item(stringResource(R.string.conta_reset_new), glyph = CupertinoGlyph.Lock,
                                tag = "home.account.password") {
                                accountMenu = false
                                conta.erro = null
                                accountRecoveryEmail = signedIn
                                showAccount = true
                            },
                            MenuEntry.Item(stringResource(R.string.conta_sair), glyph = CupertinoGlyph.ArrowUturnLeft,
                                tag = "home.account.logout") { confirmLogout = true },
                            MenuEntry.Item(stringResource(R.string.conta_excluir), glyph = CupertinoGlyph.Trash,
                                destructive = true, tag = "home.account.delete") { confirmDelete = true },
                        ),
                    )
                }
            }
            Box(Modifier.weight(1f).fillMaxWidth()) {
                if (pluginTab) com.aurea.aurea.effects.PluginHomeTab(store)   // 0.3.4 plugins
                else when (vm.tab) {
                    HomeViewModel.COMMUNITY_TAB -> com.aurea.aurea.community.CommunityScreen(store, conta, false, onSignIn = ::signIn,
                        onMural = { vm.selectTab(HomeViewModel.MURAL_TAB) },
                        openProfileId = pendingProfile, onOpenProfileConsumed = { pendingProfile = null })
                    HomeViewModel.MURAL_TAB -> com.aurea.aurea.community.MuralScreen(store, conta) { vm.selectTab(HomeViewModel.COMMUNITY_TAB) }
                    HomeViewModel.MODELS_TAB -> com.aurea.aurea.community.TemplatesScreen(store, conta, onSignIn = ::signIn,
                        onOpenProject = openProjectPath,
                        onProfile = { id -> pendingProfile = id; vm.selectTab(HomeViewModel.COMMUNITY_TAB) })
                    HomeViewModel.PROFILE_TAB -> com.aurea.aurea.community.CommunityScreen(store, conta, true)
                    else -> ProjectsTab(store, vm, projects, dialogs, openProject)
                }
            }
            Crossfade(selecting, animationSpec = tween(300), label = "base") { picking ->
                if (picking) {
                    val chosen = store.projects.filter { it.path in selection }
                    HomeSelectionBar(
                        count = selection.size,
                        onExport = { chosen.singleOrNull()?.let { dialogs.current = ProjectDialog.ExportFile(it) } },
                        onDuplicate = {
                            chosen.forEach { store.duplicateProject(it.path) }
                            vm.clearSelection()
                        },
                        onDelete = { dialogs.current = ProjectDialog.BatchDelete(selection) },
                    )
                } else {
                    // 0.3.4 plugins: a aba dos plugins entra no dock quando algum plugin ligado a declara.
                    HomeDock(
                        selected = if (pluginTab) com.aurea.aurea.effects.PLUGIN_HOME_TAB else vm.tab,
                        onSelect = { tab ->
                            if (tab == com.aurea.aurea.effects.PLUGIN_HOME_TAB) pluginTab = true
                            else { pluginTab = false; vm.selectTab(tab) }
                        },
                        onCreate = { newProject = true },
                        pluginTab = pluginTabLabel,
                    )
                }
            }
        }
        }
    }

    ProjectDialogs(store, vm, store.projects, dialogs, openProject)
    if (newProject) NewProjectSheetFor(store, vm, store.projects, onAutoEdit = {
        newProject = false
        autoEditPicker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.VideoOnly))
    }, onMusicEdit = {
        newProject = false
        musicEditPicker.launch(arrayOf("audio/*"))
    }) { newProject = false }
    if (showAccount) androidx.compose.ui.window.Dialog(
        onDismissRequest = { showAccount = false },
        properties = androidx.compose.ui.window.DialogProperties(usePlatformDefaultWidth = false),
    ) {
        Column(Modifier.fillMaxSize().background(AureaColors.Background).safeDrawingPadding()) {
            TextButton(onClick = { showAccount = false }, modifier = Modifier.align(Alignment.End).testTag("conta.fechar")) {
                Text(stringResource(R.string.editor_fechar))
            }
            Box(Modifier.weight(1f)) {
                com.aurea.aurea.conta.ContaScreen(conta, accountRecoveryEmail) { showAccount = false }
            }
        }
    }
    if (reportProblem) ReportProblemSheet(sessao = { conta.sessao() }, onResult = { store.showToast(it) }) { reportProblem = false }
    store.quarantinePrompt?.let { q -> QuarantineDialog(store, q) }
    if (confirmLogout) AureaAlert(
        title = stringResource(R.string.conta_sair),
        message = stringResource(R.string.conta_sair_mensagem),
        confirmLabel = stringResource(R.string.conta_sair),
        destructive = true,
        onConfirm = { confirmLogout = false; conta.sair() },
        onDismiss = { confirmLogout = false },
    )
    if (confirmDelete) {
        AureaAlert(
            title = stringResource(R.string.conta_excluir),
            message = stringResource(R.string.conta_excluir_mensagem),
            confirmLabel = stringResource(R.string.conta_excluir),
            destructive = true,
            onConfirm = {
                confirmDelete = false
                conta.excluirConta { ok ->
                    store.showToast(context.getString(if (ok) R.string.conta_excluida else R.string.conta_excluir_falhou))
                }
            },
            onDismiss = { confirmDelete = false },
        )
    }
    if (about) AboutScreen(store, onLicenses = { licenses = true }) { about = false }
    // Depois do Sobre: as licenças abertas de lá ficam por cima dele.
    if (licenses) LicensesScreen { licenses = false }
    val savingBackup = stringResource(R.string.project_backup_saving)
    val restoringBackup = stringResource(R.string.project_backup_restoring)
    val importingAe = stringResource(R.string.ae_importing)
    store.busyMessage?.takeIf { it == savingBackup || it == restoringBackup || it == importingAe }?.let { message ->
        androidx.compose.ui.window.Dialog(
            onDismissRequest = {},
            properties = androidx.compose.ui.window.DialogProperties(dismissOnBackPress = false, dismissOnClickOutside = false),
        ) {
            Column(
                Modifier.fillMaxWidth().background(AureaColors.Surface, RoundedCornerShape(14.dp)).padding(24.dp)
                    .testTag(if (message == importingAe) "home.import.progress" else "home.projectBackup.progress"),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                androidx.compose.material3.CircularProgressIndicator(Modifier.size(28.dp))
                Text(message, style = AureaType.Base, color = AureaColors.Text, textAlign = TextAlign.Center)
            }
        }
    }
}

/**
 * "Projeto com problema": o app fechou com o motor neste projeto (abrir,
 * importar, exportar). Ele não é aberto sozinho; a pessoa escolhe.
 */
@Composable
internal fun QuarantineDialog(store: EditorStore, q: com.aurea.aurea.diagnostics.ProjectGuard.Quarantined) {
    val title = store.quarantineTitle(q)
    val body = when (q.stage) {
        com.aurea.aurea.diagnostics.ProjectGuard.Stage.OPEN -> R.string.quarantine_body_open
        com.aurea.aurea.diagnostics.ProjectGuard.Stage.IMPORT -> R.string.quarantine_body_import
        com.aurea.aurea.diagnostics.ProjectGuard.Stage.EXPORT_VIDEO -> R.string.quarantine_body_export
        com.aurea.aurea.diagnostics.ProjectGuard.Stage.EXPORT_FILE -> R.string.quarantine_body_package
    }
    // Omega home: diálogo claro da fundação (três ações: pilha).
    AureaDialog(
        title = stringResource(R.string.quarantine_title),
        message = stringResource(body, title),
        onDismiss = { store.dismissQuarantinePrompt() },
        tag = "home.quarantine",
        actions = listOf(
            DialogAction(stringResource(R.string.quarantine_recover), DialogRole.Positive, dismiss = false) { store.recoverQuarantined(q.path) },
            DialogAction(stringResource(R.string.quarantine_delete), DialogRole.Neutral, destructive = true, dismiss = false) { store.deleteQuarantined(q.path) },
            DialogAction(stringResource(R.string.quarantine_later), DialogRole.Negative),
        ),
    )
}

/** "N pessoas cadastradas" sob o título (do Worker; guardado para abrir offline). */
@Composable
internal fun RegisteredUsersLine(count: Int?) {
    if (count == null) return
    val formatted = remember(count) { java.text.NumberFormat.getIntegerInstance().format(count) }
    Row(Modifier.testTag("home.registeredUsers").padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        Box(Modifier.size(6.dp).background(AureaColors.Success, CircleShape))
        Text(pluralStringResource(R.plurals.conta_usuarios, count, formatted), style = AureaType.Note)
    }
}

/**
 * Omega home · P0-2: o dock de 72 dp (branco, sombra de 30 dp para cima):
 * Projetos · Comunidade · [+] · Modelos · Perfil (20/12/2026). O "+" é o do AUREA
 * (D4), no centro exato: os dois grupos laterais têm o mesmo peso em qualquer largura.
 */
@Composable
internal fun HomeDock(selected: Int, onSelect: (Int) -> Unit, onCreate: () -> Unit, pluginTab: Pair<String, Char>? = null) {
    val skin = AureaSkin.on
    Box(
        if (skin) Modifier.fillMaxWidth().background(AureaColors.HomePage)
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Bottom))
            .testTag("home.dock").padding(start = 8.dp, end = 8.dp, top = 6.dp, bottom = 6.dp)
        else Modifier
            .fillMaxWidth()
            .background(AureaColors.LightSurface)
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Bottom))
            .testTag("home.dock"),
        contentAlignment = Alignment.TopCenter,
    ) {
        // Visual do AUREA: o dock solto da borda, em cápsula.
        if (skin) Box(Modifier.widthIn(max = 480.dp).fillMaxWidth().height(62.dp).background(AureaColors.Surface, AureaSkin.Capsule))
        else Box(Modifier.fillMaxWidth().height(1.dp).background(AureaColors.LightDivider))
        Row(
            Modifier.align(Alignment.TopCenter).widthIn(max = 480.dp).fillMaxWidth()
                .height(if (skin) 62.dp else OmegaHomeDims.Dock).padding(horizontal = 8.dp, vertical = if (skin) 3.dp else 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            // 20/12/2026: a primeira aba é Projetos (todos os projetos e a Lixeira), com o ícone de projetos.
            DockTab(CupertinoGlyph.RectangleStack, CupertinoGlyph.RectangleStack, stringResource(R.string.home_tab_projects),
                selected == HomeViewModel.PROJECTS_TAB, "home.projects") { onSelect(HomeViewModel.PROJECTS_TAB) }
            DockTab(CupertinoGlyph.Person3, CupertinoGlyph.Person3Fill, stringResource(R.string.social_community),
                selected == HomeViewModel.COMMUNITY_TAB, "home.community") { onSelect(HomeViewModel.COMMUNITY_TAB) }
            Box(Modifier.weight(1f), contentAlignment = Alignment.Center) {
                val createLabel = stringResource(R.string.home_new_project)
                Box(
                    Modifier
                        .then(if (skin) Modifier.size(54.dp).clip(CircleShape).drawBehind { drawCircle(AureaSkin.ballBrush(size.width)) }
                            else Modifier.size(48.dp).clip(RoundedCornerShape(15.dp)).background(AureaColors.Accent))
                        .testTag("home.create")
                        .semantics { contentDescription = createLabel }
                        .clickable(role = Role.Button, onClick = onCreate),
                    contentAlignment = Alignment.Center,
                ) {
                    CupertinoIcon(CupertinoGlyph.Plus, if (skin) 28.dp else 30.dp, if (skin) Color.White else AureaColors.OnAccent)
                }
            }
            // Modelos: edits e presets da comunidade para usar (a grade de modelos).
            DockTab(CupertinoGlyph.SquareGrid2x2, CupertinoGlyph.SquareGrid2x2, stringResource(R.string.home_tab_models),
                selected == HomeViewModel.MODELS_TAB, "home.models") { onSelect(HomeViewModel.MODELS_TAB) }
            // 1.2.0 (rascunho do dono): 2 abas de cada lado do "+": Projetos · Comunidade · + · Modelos · Perfil.
            DockTab(CupertinoGlyph.PersonCropCircle, CupertinoGlyph.PersonCropCircle, stringResource(R.string.social_profile),
                selected == HomeViewModel.PROFILE_TAB, "home.profile") { onSelect(HomeViewModel.PROFILE_TAB) }
            pluginTab?.let { (label, glyph) ->
                DockTab(glyph, glyph, label, selected == com.aurea.aurea.effects.PLUGIN_HOME_TAB, "home.pluginsTab") {
                    onSelect(com.aurea.aurea.effects.PLUGIN_HOME_TAB)
                }
            }
        }
    }
}

/**
 * Uma aba do dock: ícone de 24 dp sobre o rótulo de 12 médio. A acesa usa o
 * glifo cheio (quando o AUREA tem) e a cor plena; a apagada, o tom secundário.
 * A troca é um crossfade de 300 ms (a fileira da referência).
 */
@Composable
private fun RowScope.DockTab(icon: Char, iconOn: Char, label: String, active: Boolean, tag: String, onClick: () -> Unit) {
    val ink = if (active) (if (AureaSkin.on) AureaColors.LightText else AureaColors.LightAccentInk) else AureaColors.LightTextMuted
    Column(
        Modifier
            .weight(1f)
            .heightIn(min = 48.dp)
            .clip(RoundedCornerShape(12.dp))
            .background(if (active && !AureaSkin.on) AureaColors.AccentDim else Color.Transparent)
            .testTag(tag)
            .semantics { selected = active; contentDescription = label }
            .clickable(role = Role.Tab, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterVertically),
    ) {
        CupertinoIcon(if (active) iconOn else icon, 24.dp, ink)
        Text(
            label,
            style = OmegaHomeType.TabLabel.copy(color = ink, fontWeight = if (active) FontWeight.W600 else FontWeight.W500),
            textAlign = TextAlign.Center,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

/**
 * Omega home · P0-6: a barra de seleção (72 dp) no lugar do dock: Exportar ·
 * Duplicar · Excluir (ícone + rótulo claro). Exportar só com UM projeto (o
 * arquivo do projeto é um por vez).
 */
@Composable
internal fun HomeSelectionBar(count: Int, onExport: () -> Unit, onDuplicate: () -> Unit, onDelete: () -> Unit) {
    Box(
        Modifier
            .fillMaxWidth()
            .background(AureaColors.HomeSelectionBar)
            .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Bottom))
            .testTag("home.selection.bar"),
    ) {
        Row(
            Modifier.fillMaxWidth().height(OmegaHomeDims.SelectionBar).padding(horizontal = 8.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            SelectionAction(CupertinoGlyph.SquareArrowUp, stringResource(R.string.om_home_action_export), "home.selection.export",
                enabled = count == 1, onClick = onExport)
            SelectionAction(CupertinoGlyph.PlusSquareOnSquare, stringResource(R.string.common_duplicate), "home.selection.duplicate",
                onClick = onDuplicate)
            SelectionAction(CupertinoGlyph.Trash, stringResource(R.string.common_delete), "home.selection.delete", onClick = onDelete)
        }
    }
}

@Composable
private fun RowScope.SelectionAction(glyph: Char, label: String, tag: String, enabled: Boolean = true, onClick: () -> Unit) {
    val ink = AureaColors.HomeOnSelectionBar
    Column(
        Modifier
            .weight(1f)
            .height(48.dp)
            .clip(RoundedCornerShape(12.dp))
            .testTag(tag)
            .semantics(mergeDescendants = true) { if (!enabled) disabled() }
            .clickable(enabled = enabled, role = Role.Button, onClick = onClick)
            .alpha(if (enabled) 1f else 0.4f),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterVertically),
    ) {
        CupertinoIcon(glyph, 22.dp, ink)
        Text(label, style = OmegaHomeType.TabLabel.copy(color = ink), maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun rememberTabListState(vm: HomeViewModel, tab: Int): LazyListState {
    val state = remember { LazyListState(vm.scrollIndex(tab), vm.scrollOffset(tab)) }
    DisposableEffect(state) { onDispose { vm.saveScroll(tab, state.firstVisibleItemIndex, state.firstVisibleItemScrollOffset) } }
    return state
}
