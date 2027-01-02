package com.aurea.aurea.editor

import androidx.compose.ui.draw.drawWithCache
import com.aurea.aurea.ui.theme.AureaSkin
import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.activity.compose.BackHandler
import androidx.compose.ui.draw.clip
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.border
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsBottomHeight
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.layout.windowInsetsTopHeight
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.graphics.toArgb
import androidx.compose.runtime.Stable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.movableContentOf
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.listSaver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.zIndex
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.testTag
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.EffectsBrowserSheet
import com.aurea.aurea.editor.panels.PanelContent
import com.aurea.aurea.editor.timeline.Timeline
import com.aurea.aurea.editor.timeline.TimecodeStyle
import com.aurea.aurea.engine.KeyframeRow
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.AureaNamePrompt
import com.aurea.aurea.ui.i18n.KeepLtr
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// Estado de APRESENTAÇÃO da casca
// =============================================================================

/** Folhas e diálogos que a casca abre (um por vez). */
internal enum class ShellSheet { LayerMenu, RenameLayer, TimelineMenu, ProjectSettings, CopyPaste, GoToTime, SearchLayers, CommandSearch }

/**
 * O que está aberto na casca. Nada aqui é do projeto: o motor não sabe que
 * existe um painel aberto ou uma tela cheia. Valores do projeto (seleção,
 * transform, tempo) vêm SEMPRE do [EditorStore].
 */
@Stable
internal class EditorUi {
    var panel by mutableStateOf<EditorPanel?>(null)
    var curveReturnPanel: EditorPanel? = null
    var adding by mutableStateOf(false)
    var addTab by mutableStateOf(AddTab.Shape)
    /** Painel "Gravar voz" aberto (VoiceRecorder.kt). */
    var voice by mutableStateOf(false)
    var fullscreen by mutableStateOf(false)
    // (B10) O `showGrid` morto saiu: as guias da prévia são do motor
    // (ViewModes.grid/safe/rulers → EditorStore.setPreviewGuides).
    var effectsBrowser by mutableStateOf(false)
    var editingCutTransition by mutableStateOf<Long?>(null)
    var exporting by mutableStateOf(false)
    /** 0.4.6: o chat do assistente de IA aberto. */
    var assistant by mutableStateOf(false)
    var sheet by mutableStateOf<ShellSheet?>(null)
    /** AUREACUT: o que está aberto na tela dele (pacote cut). */
    val cut = com.aurea.aurea.cut.CutState()

    /** Um dedo manipula algo no palco: o transporte vira a barra de informações. */
    var manipulating by mutableStateOf(false)

    /** Linha de encaixe ativa (px da composição; NaN = nenhuma). Lida só no desenho. */
    var snapX by mutableFloatStateOf(Float.NaN)
    var snapY by mutableFloatStateOf(Float.NaN)

    /** Alça pega (0 = giro, 1..3 = escala; −1 = nenhuma): cresce 5 → 6 dp. */
    var grabbedHandle by mutableIntStateOf(-1)

    // Omega adicionar (área 08): os navegadores em tela cheia ("Ver tudo").
    /** Navegador de mídia (MediaBrowser.kt). */
    var mediaBrowser by mutableStateOf(false)
    /** Navegador de áudio (AudioBrowser.kt). */
    var audioBrowser by mutableStateOf(false)
    /** "Ver tudo" dos presets: o seletor completo de presets de texto. */
    var presetsBrowser by mutableStateOf(false)
    /** 01/2027: a biblioteca de modelos (MockupsBrowser.kt). */
    var mockupsBrowser by mutableStateOf(false)

    companion object {
        // Sobrevive à rotação: painel, adicionar e tela cheia voltam como estavam.
        val Saver = listSaver<EditorUi, Int>(
            save = { listOf(it.panel?.ordinal ?: -1, if (it.adding) 1 else 0, if (it.fullscreen) 1 else 0, it.addTab.ordinal) },
            restore = { s ->
                EditorUi().apply {
                    panel = EditorPanel.entries.getOrNull(s[0])
                    adding = s[1] == 1
                    fullscreen = s[2] == 1
                    addTab = AddTab.entries.getOrNull(s[3]) ?: AddTab.Shape
                }
            },
        )
    }
}

/** Abrir painel pausa a reprodução e fecha o adicionar. */
internal fun openPanel(store: EditorStore, ui: EditorUi, panel: EditorPanel) {
    if (store.playing) store.pause()
    // A plataforma pode abrir a curva noutro lugar (Aurea PC: a janelinha de Curvas).
    // Na Edição os painéis são os dela, também no PC.
    val hosted = store.uiMode == com.aurea.aurea.state.UI_MODE_COMPOSITION || store.sceneEditor
    if (hosted && panel == EditorPanel.Curve) PanelRouting.curveHost?.let { host -> if (ui.panel == EditorPanel.Curve) ui.panel = null; host(); return }
    // Os outros painéis também (Aurea PC: Efeitos no cartão da direita). Nulo no celular e no tablet.
    if (hosted && PanelRouting.panelHost?.invoke(panel) == true) { ui.adding = false; return }
    if (panel == EditorPanel.Curve && ui.panel != EditorPanel.Curve) {
        ui.curveReturnPanel = ui.panel
        store.rememberEffectCurveReturn(ui.panel == EditorPanel.Effects)
    } else if (ui.panel == EditorPanel.Curve && panel != EditorPanel.Curve) {
        store.finishEffectCurveReturn(panel == EditorPanel.Effects)
    }
    ui.adding = false
    ui.panel = panel
}

internal fun openAdjustmentEffects(store: EditorStore, ui: EditorUi, layerId: Long): Boolean {
    if (store.keySelectMode || store.layerSelectMode || store.editingSelection.size > 1) return false
    val layer = store.editingLayers.firstOrNull { it.id == layerId } ?: return false
    if (layer.cutAdjustment || (!layer.adjustment && layer.kind != com.aurea.aurea.ui.theme.LayerType.Adjustment.kind)) return false
    if (store.primary != layerId || layerId in store.timelineOnlySelection) store.select(layerId)
    if (ui.panel != EditorPanel.Effects) openPanel(store, ui, EditorPanel.Effects)
    return true
}

internal fun closeCurvePanel(store: EditorStore, ui: EditorUi) {
    store.finishEffectCurveReturn(ui.curveReturnPanel == EditorPanel.Effects)
    ui.panel = ui.curveReturnPanel
}

internal fun openAdd(store: EditorStore, ui: EditorUi, tab: AddTab = AddTab.Shape) {
    if (store.playing) store.pause()
    ui.panel = null
    // Texto tem uma peça só (legendas viraram efeito): o toque já cria o texto.
    if (tab == AddTab.Text) {
        if (store.addText() >= 0) ui.adding = false
        return
    }
    // Omega adicionar (área 08, P0-7): Desenho age na hora, como o desenho livre
    // da referência — o palco passa a receber traços, sem painel no meio.
    if (tab == AddTab.Draw) {
        ui.adding = false
        store.chooseVectorTool(2)
        return
    }
    // Omega adicionar (P0-1): tocar no botão aceso da barra fecha o painel.
    if (ui.adding && ui.addTab == tab) {
        ui.adding = false
        return
    }
    ui.addTab = tab
    ui.adding = true
}

/** Abre uma folha pausando antes (toda folha da A.01 pausava o relógio). */
internal fun openSheet(store: EditorStore, ui: EditorUi, sheet: ShellSheet) {
    if (store.playing) store.pause()
    ui.sheet = sheet
}

/**
 * Voltar (sistema e ‹ das barras) — a ordem da A.01: fecha a coisa mais
 * interna, uma por toque. Teclado e folhas modais consomem o Voltar antes de
 * chegar aqui.
 */
internal fun shellBack(store: EditorStore, ui: EditorUi) {
    if (store.aeImportExecuting) return
    // No AUREACUT quem abre e fecha é a tela dele; sem nada aberto, a ordem é a mesma.
    if (store.uiMode == com.aurea.aurea.state.UI_MODE_CUT && !store.sceneEditor && com.aurea.aurea.cut.cutBack(store, ui.cut)) return
    when {
        // Omega conteúdo (área 06): o Voltar sai do modo de texto (o texto já está salvo).
        store.textEditLayer != null -> store.closeTextEdit()
        store.sceneEditor -> store.exitSceneEditor()
        ui.adding -> ui.adding = false
        ui.fullscreen -> ui.fullscreen = false
        ui.panel == EditorPanel.Curve -> closeCurvePanel(store, ui)
        // Corrigir partes: o Voltar guarda o que foi pintado e volta aos Ajustes.
        store.characterParts.layer != null -> store.characterParts.finish()
        ui.panel != null -> ui.panel = null
        store.editingSelection.isNotEmpty() -> store.clearSelection()
        store.precompDepth > 0 -> store.closePrecomp()
        // No PC o Esc não fecha o projeto por engano: quem fecha é o X da barra.
        PlatformStudio.desktop && store.uiMode == com.aurea.aurea.state.UI_MODE_EDIT -> Unit
        else -> store.closeProject()
    }
}

// =============================================================================
// A casca
// =============================================================================

/**
 * A casca do editor (Beta A.01): topo 44 · prévia · faixa 8 · transporte 46 ·
 * timeline · painel contextual, com as alturas de [EditorLayout]. Em
 * paisagem/tablet, o layout largo da A.01 (painel à direita).
 *
 * DESEMPENHO: a prévia é `movableContentOf` — a SurfaceView do motor nunca é
 * recriada ao trocar de layout, e nenhum estado de UI entra nela (o que muda
 * é lido no desenho do overlay). O relógio e o transform são lidos só nas
 * folhas que os mostram.
 */
@Composable
fun EditorScreen(store: EditorStore) {
    LaunchedEffect(store, store.engineReady, EditorTimelineRefresh.enabled) {
        if (store.engineReady) store.setContentBoundedPlayback(EditorTimelineRefresh.enabled)
    }
    // Pedido do dono (31/12/2026): sem faixas cinza em volta do quadro; a sobra tem a cor do editor.
    val canvas = AureaColors.EditorCanvas
    LaunchedEffect(store, store.engineReady, store.uiMode, canvas, AureaSkin.on) {
        if (store.engineReady) store.setPreviewSurround(
            if (AureaSkin.on && store.uiMode == com.aurea.aurea.state.UI_MODE_COMPOSITION) canvas.toArgb() and 0xFFFFFF else -1,
        )
    }
    val ui = rememberSaveable(saver = EditorUi.Saver) { EditorUi() }
    // Aurea PC (interface do iPad): os atalhos do teclado abrem painéis desta casca.
    PanelRouting.onEditorUi?.let { hook -> DisposableEffect(ui) { hook(ui); onDispose { hook(null) } } }
    // 0.5.3 (P1-4): a Activity foi recriada (escala da fonte, idioma) com um export
    // do editor em curso. Ele continua no ViewModel, mas `exporting` não é salvo:
    // ficava sem progresso nem Cancelar na tela. A tela Exportar volta a aparecer.
    LaunchedEffect(store) { if (store.exporter.editorExportBusy) ui.exporting = true }
    StagePrefs.load(androidx.compose.ui.platform.LocalContext.current)
    // Omega conteúdo (área 06): preferências do aparelho dos editores (forma, desenho).
    ContentPrefs.load(androidx.compose.ui.platform.LocalContext.current)
    val selectionSize by remember { derivedStateOf { store.editingSelection.size } }
    val hasLayers by remember { derivedStateOf { store.layers.isNotEmpty() } }

    // Seleção vazia ou lote fecha o painel. Trocar de UMA camada para outra
    // (as setas ‹ › da timeline compacta) mantém o painel: o painel lê a
    // camada nova do store.
    LaunchedEffect(selectionSize) {
        // 18/12 (item 10): saindo do projeto (a seleção é limpa com a Home já na tela), o
        // painel fica até o editor sumir: fechá-lo mudava a altura da prévia na saída.
        if (store.screen != com.aurea.aurea.state.Screen.Editor) return@LaunchedEffect
        if (selectionSize != 1 && ui.panel != EditorPanel.Captions) ui.panel = null
    }
    // Omega conteúdo (área 06, P0-7): o editor que a camada recém-criada pede
    // (desenho, Editar pontos) abre aqui; trocar de camada sai do modo de texto.
    val contentRequest = store.contentEditorRequest
    LaunchedEffect(contentRequest, store.primary) {
        val request = contentRequest ?: return@LaunchedEffect
        if (store.primary == null) return@LaunchedEffect
        store.contentEditorRequest = null
        openPanel(store, ui, when (request) {
            EditorStore.ContentEditorRequest.Drawing -> EditorPanel.Drawing
            EditorStore.ContentEditorRequest.EditPoints -> EditorPanel.EditPoints
        })
    }
    // Funções F10: um painel pede os Ajustes do projeto numa aba (ex.: o Desfoque de
    // movimento da camada leva ao obturador da composição em Prévia e render).
    val settingsRequest = ProjectSettingsRequest.open
    LaunchedEffect(settingsRequest) {
        if (!settingsRequest) return@LaunchedEffect
        ProjectSettingsRequest.open = false
        openSheet(store, ui, ShellSheet.ProjectSettings)
    }
    LaunchedEffect(store.primary, selectionSize) {
        val editing = store.textEditLayer
        if (editing != null && (store.primary != editing || selectionSize != 1)) store.closeTextEdit()
    }
    ImmersiveMode(ui.fullscreen)
    BackHandler { shellBack(store, ui) }
    // Logo depois do registro acima: o Aurea PC guarda qual é o "voltar" da tela.
    PlatformStudio.onShell?.let { mark -> androidx.compose.runtime.DisposableEffect(Unit) { mark(); onDispose { } } }
    // Voltou do seletor do sistema (mídia, arquivo): o quadro apresentado com
    // a janela escondida pode ter sido descartado — reapresenta ao voltar e
    // de novo quando a animação de volta termina.
    val lifecycleOwner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val handler = android.os.Handler(android.os.Looper.getMainLooper())
        val observer = androidx.lifecycle.LifecycleEventObserver { _, event ->
            if (event == androidx.lifecycle.Lifecycle.Event.ON_RESUME) {
                store.invalidatePreview()
                handler.postDelayed({ store.invalidatePreview() }, 350)
            }
            // App em segundo plano: o play não continua soando por baixo (e
            // não volta sozinho ao reabrir). Pausar parado não faz nada.
            if (event == androidx.lifecycle.Lifecycle.Event.ON_STOP) store.pause()
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
            handler.removeCallbacksAndMessages(null)
        }
    }
    // O editor saiu da tela (voltou aos projetos por qualquer caminho): a
    // reprodução e o som param junto — o áudio seguia tocando na Home.
    DisposableEffect(store) { onDispose { store.pause() } }

    // A barra de adicionar fica embaixo sem camada escolhida — e também com a
    // camada só "na mão" da timeline (segurada/arrastada sem abrir as opções):
    // a geometria não muda no meio do gesto. Escolhendo keyframes, a timeline
    // fica alta (sem barra).
    val timelineOnly = store.groupInnerSelection == null && store.editingSelection.isNotEmpty() && store.selection == store.timelineOnlySelection
    val addBarState = selectionSize == 0 || (timelineOnly && !store.keySelectMode)
    val liveContent = when {
        // Omega adicionar (área 08, P0-1): o conteúdo embutido acima da barra.
        ui.adding && addBarState -> SheetContent.Adding
        ui.adding -> SheetContent.None
        // Legendas não dependem de camada escolhida: não passam pelo portão do
        // `selectionSize == 1` que vale para os painéis que EDITAM a camada.
        ui.panel == EditorPanel.Captions -> SheetContent.Panel
        ui.panel == EditorPanel.Curve && selectionSize == 1 -> SheetContent.Curve
        ui.panel != null && selectionSize == 1 -> SheetContent.Panel
        timelineOnly -> if (store.keySelectMode) SheetContent.None else SheetContent.AddBar
        selectionSize >= 2 -> SheetContent.Batch
        selectionSize == 1 -> SheetContent.Dock
        else -> SheetContent.AddBar
    }
    // 18/12 (item 10, "zoom sozinho ao sair"): o closeProject limpa a seleção no mesmo
    // passo em que a Home vira a tela, e o editor ainda desliza para fora por 500 ms
    // (AureaApp). Sem seleção o conteúdo de baixo trocava (painel/doca → barra de
    // adicionar) e a prévia mudava de tamanho no meio da saída. Saindo, fica o último layout.
    val heldContent = remember { arrayOfNulls<SheetContent>(1) }
    val content = if (store.screen != com.aurea.aurea.state.Screen.Editor) heldContent[0] ?: liveContent
        else liveContent.also { heldContent[0] = it }
    // Keep the native surface across fullscreen and panel changes (same parent).
    // A workspace transition must dispose its whole layout instead: moving the
    // AndroidView out of the removed scene Column leaves its trailing controls
    // attached to the Compose owner (including live, focusable numeric fields).
    // Trocar a interface (Edição ↔ Composição) também é uma troca de layout
    // inteiro: movido da coluna da Edição, o palco deixava um nó vazio de meia
    // tela acima dele, e o "+" da Composição empurrava timeline e barra para
    // fora da tela.
    // 0.5.3: a troca entre o layout estreito e o largo (girar o aparelho, tela
    // cheia ou a curva em paisagem) também é troca de pai: o palco movido do
    // WideEditor para o NarrowEditor deixava o mesmo nó vazio de meia tela, e o
    // primeiro toque que mudava o conteúdo de baixo (Elemento, Mídia…) jogava o
    // palco para o pé da tela e a timeline e a barra para fora (vídeo do relato,
    // reproduzido no emulador girando a tela). O palco agora é um por família de
    // layout (a chave `wide`, dentro do BoxWithConstraints abaixo); dentro da
    // mesma família ele continua móvel.

    // 0.3.3 recursos: a divisa palco/timeline volta. A altura do palco que a
    // pessoa escolheu arrastando o transporte (0 = automática: zona de 280),
    // guardada no aparelho como na 0.3.2.
    val previewPrefs = androidx.compose.ui.platform.LocalContext.current.let { context -> remember { context.getSharedPreferences(PREVIEW_PREFS, android.content.Context.MODE_PRIVATE) } }
    val previewPreference = remember { mutableFloatStateOf(previewPrefs.getFloat(PREVIEW_HEIGHT_KEY, 0f)) }
    // 20/12/2026 (pedido dos usuários): a altura do painel de baixo escolhida na alça (0 = padrão).
    val panelPreference = remember { mutableFloatStateOf(previewPrefs.getFloat(PANEL_HEIGHT_KEY, 0f)) }
    // A Edição vale em todos os níveis (dentro de grupo também).
    val studioWorkspace = store.uiMode == com.aurea.aurea.state.UI_MODE_EDIT
    // AUREACUT: tela, painéis e linha do tempo próprios (pacote cut); só a Cena 3D é a de sempre.
    val cutWorkspace = store.uiMode == com.aurea.aurea.state.UI_MODE_CUT && !store.sceneEditor
    Box(Modifier.fillMaxSize().background(AureaColors.EditorCanvas)) {
        Column(Modifier.fillMaxSize()) {
            // As barras do sistema são tratadas UMA vez, aqui: a de status no
            // fundo do editor e a de navegação no tom da barra de adicionar
            // (redesenho 2026-09-29: as duas emendam sem faixa preta).
            Spacer(Modifier.fillMaxWidth().windowInsetsTopHeight(WindowInsets.statusBars).background(AureaColors.EditorCanvas))
            BoxWithConstraints(
                Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .windowInsetsPadding(WindowInsets.safeDrawing.only(WindowInsetsSides.Horizontal)),
            ) {
                val w = maxWidth.value
                val h = maxHeight.value
                val mobileWorkspace = !com.aurea.aurea.ui.platform.PlatformFeatures.desktopAe
                val floatingText = store.textEditLayer != null && !studioWorkspace && !cutWorkspace && !ui.fullscreen && !store.sceneEditor && mobileWorkspace &&
                    w >= 600f && LocalConfiguration.current.smallestScreenWidthDp >= 600
                val floatingCurve = !studioWorkspace && !cutWorkspace && !ui.fullscreen && !store.sceneEditor && content == SheetContent.Curve &&
                    mobileWorkspace && w >= 600f && h >= 430f
                val wide = !ui.fullscreen && (ui.panel != EditorPanel.Curve || floatingCurve) && EditorLayout.isWide(w, h)
                val layoutContent = if (floatingCurve) SheetContent.Dock else content
                val fontScale = androidx.compose.ui.platform.LocalDensity.current.fontScale
                // Um palco por pai (ver o comentário acima): mudou o layout, o palco é
                // recriado no lugar novo em vez de movido (o nó movido deixava o vazio).
                val stage = remember(store, ui, store.sceneEditor, studioWorkspace, cutWorkspace,
                    if (studioWorkspace) EditorLayout.editIsWide(w, h) && !ui.fullscreen else wide) {
                    movableContentOf { modifier: Modifier -> PreviewStage(store, ui, modifier) }
                }
                val sheetWidth = EditorLayout.wideSheetWidth(w)
                val aspect = if (store.project.width > 0 && store.project.height > 0) store.project.width.toFloat() / store.project.height else 0f
                // Omega chrome (área 02, P0-4): com a seleção múltipla a timeline fica com a
                // zona inteira e a barra inferior flutua por cima dela (sem painel de lote).
                val m = EditorLayout.solve(h, if (layoutContent == SheetContent.Batch) SheetContent.None else layoutContent, ui.fullscreen, w, aspect,
                    preferred = previewPreference.floatValue,  // 0.3.3 recursos: a divisa
                    fontScale = fontScale,
                    // 19/12/2026 (idêntico ao AM): abrir um painel não muda o tamanho da prévia.
                    fixedPreview = com.aurea.aurea.config.UiV2.animV2 || amFlowOn,
                    panelPreferred = panelPreference.floatValue)
                if (store.sceneEditor) {
                    // Aurea PC: a Cena 3D do PC (SceneWorkspaceHost); nulo no celular = a de sempre.
                    val platformScene = SceneWorkspaceHost.workspace
                    if (platformScene != null) platformScene(store, ui, stage) else SceneLayoutWorkspace(store, ui, stage)
                } else if (cutWorkspace) {
                    com.aurea.aurea.cut.AureaCutEditor(store, ui.cut, w, h) { ui.exporting = true }
                } else if (studioWorkspace) {
                    StudioEditor(store, ui, stage, wide = EditorLayout.editIsWide(w, h) && !ui.fullscreen)
                } else if (wide) {
                    // Tablet deitado: o painel é alto e os controles descem para perto da mão.
                    androidx.compose.runtime.CompositionLocalProvider(
                        com.aurea.aurea.editor.panels.LocalTallPanel provides (mobileWorkspace && h >= 600f),
                    ) { PlatformWideEditor(store, ui, layoutContent, h, sheetWidth, stage, floatingText = floatingText) }
                } else {
                    // 0.3.3 recursos: a divisa (arrastar o transporte; toque duplo = automática).
                    NarrowEditor(store, ui, layoutContent, m, stage, EditorLayout.maxPreview(h),
                        onPreviewResize = { previewPreference.floatValue = it },
                        onPreviewCommit = { previewPrefs.edit().putFloat(PREVIEW_HEIGHT_KEY, previewPreference.floatValue).apply() },
                        onPreviewReset = {
                            previewPreference.floatValue = 0f
                            previewPrefs.edit().remove(PREVIEW_HEIGHT_KEY).apply()
                        }, floatingText = floatingText,
                        // 20/12/2026: a alça do painel (fluxo novo). Arrastar escolhe a altura do painel e
                        // devolve a prévia à automática (zona = painel + faixa de foco): fechar o painel
                        // depois não muda a prévia. A divisa da barra de reprodução continua igual.
                        panelResize = if (amFlowOn && m.overlay && m.sheet > 0f) PanelResize(
                            height = m.sheet,
                            min = minOf(EditorLayout.panelMin(fontScale), EditorLayout.panelCeiling(h, fontScale)),
                            max = EditorLayout.panelCeiling(h, fontScale),
                            set = {
                                panelPreference.floatValue = it
                                previewPreference.floatValue = 0f
                            },
                            commit = {
                                previewPrefs.edit().putFloat(PANEL_HEIGHT_KEY, panelPreference.floatValue)
                                    .remove(PREVIEW_HEIGHT_KEY).apply()
                            },
                        ) else null)
                }

                if (floatingCurve && store.textEditLayer == null) {
                    val shape = androidx.compose.foundation.shape.RoundedCornerShape(20.dp)
                    val textLayoutBeside = ui.curveReturnPanel == EditorPanel.TextLayout && wide
                    val inspectorWidth = if (wide) sheetWidth else 0f
                    val card = EditorLayout.floatingCurve(w, h, m.zone, wide, inspectorWidth)
                    val margin = EditorLayout.FLOATING_CURVE_MARGIN
                    Box(Modifier.align(if (textLayoutBeside) Alignment.BottomEnd else Alignment.BottomStart)
                        .padding(start = margin.dp, end = ((if (textLayoutBeside) inspectorWidth else 0f) + margin).dp, bottom = card.bottom.dp)
                        .width(card.width.dp).height(card.height.dp).clip(shape)
                        .background(AureaColors.EditorPanel).testTag("curve.floating")
                        .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } }) {
                        PanelContent(store, EditorPanel.Curve, onClose = { closeCurvePanel(store, ui) },
                            onOpenPanel = { openPanel(store, ui, it) }, onOpenEffectsBrowser = { ui.effectsBrowser = true })
                    }
                }
                if (floatingText) TextEditPanel(store, Modifier.matchParentSize(), floating = true)

                // Omega adicionar (área 08, P0-1): o adicionar é embutido acima da barra
                // (NarrowEditor/WideEditor). Só a interface de Edição, que não tem a
                // barra, segue com a janela.
                if (ui.adding && !store.sceneEditor && studioWorkspace && !PlatformStudio.desktop) AddLayerOverlay(store, ui)
                // Adicionar aberto: tocar no palco fecha (o palco não recebe o toque).
                if (ui.adding && content == SheetContent.Adding && !wide && !ui.fullscreen && !store.sceneEditor &&
                    !studioWorkspace && !cutWorkspace) {
                    Box(
                        Modifier
                            .fillMaxWidth()
                            .height((m.topBar + m.preview + EditorLayout.TRANSPORT).dp)
                            .background(androidx.compose.ui.graphics.Color.Black.copy(alpha = 0.45f))
                            .testTag("editor.dock.veil")
                            .pointerInput(Unit) { detectTapGestures { ui.adding = false } },
                    )
                }
                // Gravar voz: o painel por cima da timeline, com o palco à vista
                // (também na cena 3D, cujo adicionar tem a mesma aba Áudio).
                if (ui.voice) VoiceRecorderOverlay(store) { ui.voice = false }
                // 0.3.4 plugins: o painel de plugin aberto (moldura comum), alertas e consentimento.
                com.aurea.aurea.effects.PluginEditorPanelHost(store, Modifier.align(Alignment.BottomCenter))
                // A.01: o círculo "Voltar ao editor" no canto (a HEAD perdeu — bug 1).
                if (ui.fullscreen && !cutWorkspace) {
                    val backLabel = stringResource(R.string.editor_voltar_editor)
                    Box(
                        Modifier
                            .align(Alignment.TopEnd)
                            .padding(10.dp)
                            .size(40.dp)
                            .semantics { contentDescription = backLabel }
                            .background(ShellColors.FloatingDark, CircleShape)
                            .tocavel { ui.fullscreen = false },
                        contentAlignment = Alignment.Center,
                    ) {
                        CupertinoIcon(CupertinoGlyph.FullscreenExit, 24.dp, AureaColors.Text)
                    }
                }
            }
            Spacer(Modifier.fillMaxWidth().windowInsetsBottomHeight(WindowInsets.navigationBars).background(AureaColors.EditorBar))
        }
        BusyOverlay(store)
    }

    ShellSheets(store, ui)
    // 1.0.2: o painel Pre Render & Pre Export e o player do pré-export.
    if (store.preRenderPanelOpen) PreRenderPanel(store)
    store.preExportWatching?.let { PreExportPlayer(store, it) }
    // Omega painel: (área 04, P1-12) o cartão "ainda não há presets" do painel da camada.
    LayerPresetsEmptyDialog(store, ui)
    if (ui.effectsBrowser) EffectsBrowserSheet(store, onOpenPanel = { openPanel(store, ui, it) }) { ui.effectsBrowser = false }
    ui.editingCutTransition?.let { layer ->
        val info = remember(store.layers, layer) { store.cutTransitionLayerInfo(layer) }
        if (info != null) {
            TransitionLibraryDialog(store, info.outgoing to info.incoming,
                onDismiss = { ui.editingCutTransition = null }, onApply = { ui.editingCutTransition = null })
        } else {
            LaunchedEffect(layer) { ui.editingCutTransition = null }
        }
    }
    store.expressionTarget?.let { com.aurea.aurea.editor.panels.ExpressionSheet(store, it) }
    // 1.0.8: Edição automática (dock do clipe de vídeo, ou o vídeo que a Home acabou de importar).
    if (store.autoEdit.target != null) com.aurea.aurea.autoedit.AutoEditSheet(store)
    // 1.2.0: Biblioteca de edits (dock da música, ou a música que a Home acabou de importar).
    if (store.lyricEdits.target != null) com.aurea.aurea.autoedit.LyricEditsSheet(store)
    if (store.areaDeepLight.target != null) {
        AreaDeepLightSheet(store.areaDeepLight, onMaps = { layer ->
            val applied = store.applyAreaDeepLightMaps(layer)
            if (applied) openPanel(store, ui, EditorPanel.Effects)
            applied
        }) { group, foreground, contentFrame, mode ->
            if (store.openAreaDeepLightResult(group, foreground, contentFrame, mode)) {
                openPanel(store, ui, EditorPanel.Effects)
            }
        }
    }
    // AureaEnchance Image 1.0: ⋮ da camada de imagem e a ferramenta do Estúdio.
    if (store.imageEnhance.target != null) ImageEnhanceScreen(store.imageEnhance) { store.imageEnhanceApplied() }
    // 1.1.6: Cena 3D (IA) — catálogo de efeitos (ferramenta) e barra do topo.
    if (store.depthScene.target != null) {
        DepthSceneSheet(store.depthScene) { layer, subject, cameraKept ->
            if (store.openDepthSceneResult(layer, subject, cameraKept)) openPanel(store, ui, EditorPanel.Effects)
        }
    }
    // 1.1.4: derivado — ler `layers` direto aqui recompunha a tela inteira do editor
    // a cada passo de um arrasto de clipe; só a troca do primeiro vídeo importa.
    val firstVideo by remember { derivedStateOf { store.layers.firstOrNull { it.kind == 1 }?.id } }
    androidx.compose.runtime.LaunchedEffect(store.projectGeneration, firstVideo) { store.autoEdit.onLayers(store.projectGeneration, firstVideo) }
    val firstMusic by remember { derivedStateOf { store.layers.firstOrNull { it.kind == 3 }?.id } }
    androidx.compose.runtime.LaunchedEffect(store.projectGeneration, firstMusic) { store.lyricEdits.onLayers(store.projectGeneration, firstMusic) }
    // 0.5.4: texto 3D pedido sem o acesso (Text3DGate em EditorStore.addText3D): o paywall (assinatura do
    // Texto 3D ou AureaHyper; 16/11/2026).
    if (store.hyperLockedPrompt) com.aurea.aurea.hyper.PaywallDialog(com.aurea.aurea.hyper.PaidItem.text3d(), null) { store.hyperLockedPrompt = false }
    // 1.1.1: Area Deep Light sem o AureaHyper (EditorStore.openAreaDeepLight).
    if (store.hyperEffectPrompt != 0) {
        com.aurea.aurea.hyper.PaywallDialog(com.aurea.aurea.hyper.PaidItem.effect(store.hyperEffectPrompt),
            androidx.compose.ui.res.stringResource(R.string.deep_light_title)) { store.hyperEffectPrompt = 0 }
    }
    // 1.0.2: Neural (IA) do Retime óptico sem o AureaHyper (EditorStore.setEffectParam).
    if (store.hyperOptionPrompt) {
        val item = if (store.hyperOptionSubscriptionOnly) com.aurea.aurea.hyper.PaidItem.subscriptionTools
            else com.aurea.aurea.hyper.PaidItem.hyperTools
        com.aurea.aurea.hyper.PaywallDialog(item, null) { store.hyperOptionPrompt = false }
    }
    // Omega adicionar (área 08, P2-4): o "Fundo" das sub-páginas leva aos ajustes do projeto.
    if (ui.exporting) ExportScreen(store, onOpenProjectSettings = { ui.exporting = false; openSheet(store, ui, ShellSheet.ProjectSettings) }) { ui.exporting = false }
    // 0.4.6: o assistente de IA; o painel que ele pede fecha o chat e abre no editor.
    // AureaMCP substitui o chat de IA (0.4.6); o chat antigo volta com AureaMcpFlags.legacyChat.
    if (ui.assistant) {
        if (com.aurea.aurea.mcp.AureaMcpFlags.legacyChat) com.aurea.aurea.assistant.AssistantSheet(store.assistant) { ui.assistant = false }
        else com.aurea.aurea.mcp.AureaMcpScreen(store.mcp) { ui.assistant = false }
    }
    val assistantPanel = store.assistantPanel
    LaunchedEffect(assistantPanel) {
        val panel = assistantPanel ?: return@LaunchedEffect
        store.assistantPanel = null
        ui.assistant = false
        if (store.uiMode == com.aurea.aurea.state.UI_MODE_CUT && com.aurea.aurea.cut.openCutPanel(store, ui.cut, panel)) return@LaunchedEffect
        when (panel) {
            "media" -> ui.mediaBrowser = true
            "export" -> ui.exporting = true
            "captions" -> openPanel(store, ui, EditorPanel.Captions)
            "effects" -> ui.effectsBrowser = true
            "text" -> openPanel(store, ui, EditorPanel.Text)
            "audio" -> ui.audioBrowser = true
            "scene3d" -> store.enterSceneEditor()
        }
    }
    // Omega adicionar (área 08, P1-1/P1-3/P0-6): os "Ver tudo" em tela cheia.
    // Adicionar algo fecha o navegador e o painel de adicionar.
    if (ui.mediaBrowser) MediaBrowser(store, onAdded = { ui.adding = false }) { ui.mediaBrowser = false }
    if (ui.audioBrowser) AudioBrowser(store, onAdded = { ui.adding = false }) { ui.audioBrowser = false }
    if (ui.presetsBrowser) TextPresetsBrowser(store, onAdded = { ui.adding = false }) { ui.presetsBrowser = false }
    if (ui.mockupsBrowser) MockupsBrowser(store, onAdded = { openPanel(store, ui, EditorPanel.Mockup) }) { ui.mockupsBrowser = false }
}

@Composable
private fun NarrowEditor(
    store: EditorStore,
    ui: EditorUi,
    content: SheetContent,
    m: EditorMetrics,
    stage: @Composable (Modifier) -> Unit,
    // 0.3.3 recursos: a divisa palco/timeline.
    maxPreview: Float = EditorLayout.PREVIEW_MIN,
    onPreviewResize: (Float) -> Unit = {},
    onPreviewCommit: () -> Unit = {},
    onPreviewReset: () -> Unit = {},
    floatingText: Boolean = false,
    panelResize: PanelResize? = null,
) {
    Column(Modifier.fillMaxSize().background(AureaColors.EditorCanvas)) {
        // Omega conteúdo (área 06): os popups da barra de estilo descem por cima do palco.
        if (!ui.fullscreen) Box(Modifier.fillMaxWidth().height(m.topBar.dp).zIndex(if (store.textEditLayer != null) 2f else 0f)) { TopBarHost(store, ui) }
        val previewH = if (ui.fullscreen) (m.preview - ShellDims.FullscreenTimeBar.value).coerceAtLeast(0f) else m.preview
        // O palco e a timeline NÃO espelham em árabe: o quadro 0 fica à
        // esquerda e o tempo anda para a direita em qualquer idioma.
        // Redesenho: a prévia ocupa a largura toda com 8 dp de margem dos lados.
        KeepLtr {
            stage(
                Modifier.fillMaxWidth()
                    .padding(horizontal = if (AureaSkin.on && !ui.fullscreen) 8.dp else if (ui.fullscreen || amFlowOn) 0.dp else ShellDims.PreviewMargin)
                    .height(previewH.dp)
                    // UI v2 (imagem do dono): a prévia de borda a borda entre dois fios.
                    .then(if (ui.fullscreen || !amFlowOn) Modifier else if (AureaSkin.on) Modifier.stageCard() else Modifier.drawWithContent {
                        drawContent()
                        val line = 1.dp.toPx()
                        val ink = androidx.compose.ui.graphics.Color.White.copy(alpha = 0.35f)
                        drawRect(ink, size = androidx.compose.ui.geometry.Size(size.width, line))
                        drawRect(ink, androidx.compose.ui.geometry.Offset(0f, size.height - line), androidx.compose.ui.geometry.Size(size.width, line))
                    }),
            )
        }
        if (ui.fullscreen) {
            FullscreenTimeBar(store)
            TransportBar(store, ui)
        } else if (store.textEditLayer != null && !floatingText) {
            // Omega conteúdo (área 06, P0-1): o modo de texto ocupa o painel grande,
            // do transporte até o fim (a faixa de entrada no topo dele).
            TextEditPanel(store, Modifier.fillMaxWidth().height((m.strip + m.transport + m.zone).dp))
        } else {
            // 0.3.3 recursos: a divisa palco/timeline volta, como na 0.3.2 — arrastar
            // na vertical no transporte (fora dos botões) troca palco por timeline
            // (sobe ou desce a timeline); toque duplo volta à altura automática.
            // O inspetor fica sobre a timeline.
            val preview by rememberUpdatedState(m.preview)
            val max by rememberUpdatedState(maxPreview)
            val resize by rememberUpdatedState(onPreviewResize)
            val commit by rememberUpdatedState(onPreviewCommit)
            val reset by rememberUpdatedState(onPreviewReset)
            Column(
                Modifier.fillMaxWidth().testTag("editor.previewDivider")
                    .then(if (amFlowOn) Modifier.previewDividerDrag(
                        start = { preview }, move = { resize(it.coerceIn(EditorLayout.PREVIEW_MIN, max)) }, end = { commit() },
                    ) else Modifier.pointerInput(Unit) {
                        var start = 0f
                        var travel = 0f
                        detectVerticalDragGestures(
                            onDragStart = { start = preview; travel = 0f },
                            onDragEnd = { commit() },
                            onDragCancel = { commit() },
                            onVerticalDrag = { change, dy ->
                                change.consume()
                                travel += dy / density
                                resize((start + travel).coerceIn(EditorLayout.PREVIEW_MIN, max))
                            },
                        )
                    })
                    .pointerInput(Unit) { detectTapGestures(onDoubleTap = { reset() }) },
            ) {
                TransportBar(store, ui)
            }
        }
        if (!ui.fullscreen && (store.textEditLayer == null || floatingText)) {
            // Camada escolhida (doca aberta): a timeline vira a fileira única dela,
            // como com painel aberto — as setas trocam de camada e tocar na barra
            // volta à timeline inteira. O ícone do tipo abre as trilhas da camada
            // (e a timeline fica inteira enquanto estão abertas); arrastar só rola.
            //
            // Sem camada, a timeline (210) e a barra de adicionar (70) ficam
            // empilhadas. O inspetor reserva uma zona maior e deixa a régua e
            // a linha em foco à vista.
            Box(Modifier.fillMaxWidth().height(m.zone.dp)) {
                Column(Modifier.fillMaxSize()) {
                    // 0.3.6: o que o painel por cima (doca/painel) ou o adicionar cobre embaixo.
                    val covered = when {
                        m.overlay -> m.obscuredTimeline
                        content == SheetContent.Adding -> EditorLayout.addContent(m)
                        // 1.1.6: a barra de várias camadas (MultiSelectBottomBar,
                        // 42 + 6) flutua sobre a timeline: as últimas linhas
                        // ficavam embaixo dela sem rolagem para chegar nelas.
                        content == SheetContent.Batch -> MULTI_SELECT_BAR_COVER
                        else -> 0f
                    }
                    KeepLtr { TimelineHost(store, ui, Modifier.fillMaxWidth().height(m.timeline.dp),
                        compactDock = content == SheetContent.Dock, obscuredBottom = covered,
                        floatingCurve = content == SheetContent.Dock && ui.panel == EditorPanel.Curve) }
                    // Real Camera ligada: os controles dela ocupam a área de painéis.
                    if (!m.overlay && content != SheetContent.Batch && (content != SheetContent.None || realCameraShowing(store))) {
                        ContextArea(store, ui, content, Modifier.fillMaxWidth().height(m.sheet.dp))
                    }
                }
                // Omega chrome (área 02, P0-4): a barra inferior flutuante da seleção múltipla.
                if (content == SheetContent.Batch && !realCameraShowing(store)) {
                    KeepLtr { MultiSelectBottomBar(store, Modifier.align(Alignment.BottomCenter)) }
                }
                if (m.overlay) {
                    // 0.3.4 painéis: o painel de propriedade tem a zona inteira menos a faixa de
                    // foco (régua + linha em foco + folga; EditorLayout.timelineFocus).
                    ContextArea(
                        store, ui, content,
                        resize = panelResize,
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .fillMaxWidth()
                            .height(m.sheet.dp)
                            // O painel por cima segura o toque: nada passa para a timeline embaixo.
                            .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } }
                            // UI v2 (teste): arrastar para baixo num ponto que nenhum controle usa
                            // (cabeçalho, vão entre linhas) fecha o painel.
                            .then(if (com.aurea.aurea.config.UiV2.animV2) Modifier.pointerInput(Unit) {
                                val closeAfter = UiV2Panel.SWIPE_CLOSE_DP * density
                                awaitEachGesture {
                                    val down = awaitFirstDown(requireUnconsumed = false)
                                    if (down.position.y > UiV2Panel.HEADER_DP * density) return@awaitEachGesture
                                    var dx = 0f
                                    var dy = 0f
                                    while (true) {
                                        val ev = awaitPointerEvent()
                                        val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                                        if (!ch.pressed) break
                                        // Um controle de dentro (lista, slider, régua) já usou o arrasto.
                                        if (ch.isConsumed) break
                                        val step = ch.position - ch.previousPosition
                                        dx += step.x
                                        dy += step.y
                                        if (UiV2Panel.closes(dx, dy, closeAfter)) {
                                            ch.consume()
                                            ui.panel = null
                                            break
                                        }
                                    }
                                }
                            } else Modifier),
                    )
                }
                // Omega adicionar (área 08, P0-1): o conteúdo do botão aberto (193 dp)
                // por cima da timeline, encostado na barra de adicionar, que fica.
                if (content == SheetContent.Adding) {
                    // 0.3.6: com o adicionar aberto, o pedaço da timeline (régua) que fica à
                    // vista só FECHA o adicionar: o toque é consumido inteiro e não puxa a
                    // régua nem leva o cabeçote (antes um toque de sair arrastava o tempo).
                    Box(
                        Modifier
                            .align(Alignment.TopCenter)
                            .fillMaxWidth()
                            .height(m.timeline.dp)
                            // 0.4.1 (mockup "interface 03"): com a gaveta aberta, o resto escurece.
                            .background(androidx.compose.ui.graphics.Color.Black.copy(alpha = 0.45f))
                            .testTag("editor.adding.dismiss")
                            .pointerInput(Unit) {
                                awaitEachGesture {
                                    awaitFirstDown(requireUnconsumed = false).consume()
                                    do {
                                        val event = awaitPointerEvent()
                                        event.changes.forEach { it.consume() }
                                    } while (event.changes.any { it.pressed })
                                    ui.adding = false
                                }
                            },
                    )
                    AddLayerPanel(
                        store, ui,
                        Modifier
                            .align(Alignment.BottomCenter)
                            .padding(bottom = m.sheet.dp)
                            .fillMaxWidth()
                            .height(EditorLayout.addContent(m).dp)
                            .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } },
                    )
                }
            }
        }
    }
}

@Composable
internal fun WideEditor(
    store: EditorStore,
    ui: EditorUi,
    content: SheetContent,
    totalHeight: Float,
    sheetWidth: Float,
    stage: @Composable (Modifier) -> Unit,
    floatingText: Boolean = false,
) {
    Column(Modifier.fillMaxSize().background(AureaColors.EditorCanvas)) {
        // Omega conteúdo (área 06): os popups da barra de estilo descem por cima do palco.
        Box(Modifier.fillMaxWidth().zIndex(if (store.textEditLayer != null) 2f else 0f)) { TopBarHost(store, ui) }
        Row(Modifier.weight(1f).fillMaxWidth()) {
            Column(Modifier.weight(1f).fillMaxHeight()) {
                // Palco e timeline em LTR mesmo em árabe (ver `KeepLtr`).
                KeepLtr {
                    stage(Modifier.fillMaxWidth().weight(1f).padding(horizontal = ShellDims.PreviewMargin).then(if (AureaSkin.on) Modifier.stageCard() else Modifier))
                    TransportBar(store, ui)
                    TimelineHost(store, ui, Modifier.fillMaxWidth().height(EditorLayout.wideTimeline(totalHeight).dp),
                        floatingCurve = content == SheetContent.Dock && ui.panel == EditorPanel.Curve)
                }
                // A barra de adicionar na base da coluna do palco.
                // Omega adicionar (área 08): também com o adicionar aberto.
                if (content == SheetContent.AddBar || content == SheetContent.Adding) AddBar(store, ui, Modifier.fillMaxWidth().height(ShellDims.AddBar))
            }
            // No largo a folha fica sempre à direita; sem nada escolhido ela
            // mostra a dica do palco.
            if (store.textEditLayer != null && !floatingText) {
                // Omega conteúdo (área 06, P0-1): no layout largo o painel grande do
                // modo de texto fica na folha da direita.
                TextEditPanel(store, Modifier.width(sheetWidth.dp).fillMaxHeight())
            } else if (content == SheetContent.Adding) {
                // Omega adicionar (área 08, P0-1): o conteúdo do botão aberto na folha
                // da direita (um painel só: nada de janela por cima).
                Box(Modifier.width(sheetWidth.dp).fillMaxHeight().background(AureaColors.AddPanel)) {
                    AddLayerPanel(store, ui, Modifier.fillMaxSize())
                }
            } else {
                val retained = ui.curveReturnPanel?.takeIf { content == SheetContent.Dock && ui.panel == EditorPanel.Curve && it == EditorPanel.TextLayout }
                val c = when {
                    retained != null -> SheetContent.Panel
                    content == SheetContent.None || content == SheetContent.AddBar -> SheetContent.Hint
                    else -> content
                }
                ContextArea(store, ui, c, Modifier.width(sheetWidth.dp).fillMaxHeight(), retainedPanel = retained)
            }
        }
    }
}

/**
 * O palco num cartão de cantos redondos. A imagem vem de uma superfície do sistema, que não aceita
 * recorte: os quatro cantos são pintados por cima com o fundo do editor.
 */
private fun Modifier.stageCard(): Modifier = drawWithCache {
    val r = androidx.compose.ui.geometry.CornerRadius(20.dp.toPx())
    val corners = androidx.compose.ui.graphics.Path().apply {
        fillType = androidx.compose.ui.graphics.PathFillType.EvenOdd
        // Meio pixel de folga: sem a beirada da superfície aparecendo no arredondamento.
        addRect(androidx.compose.ui.geometry.Rect(-1f, -1f, size.width + 1f, size.height + 1f))
        addRoundRect(androidx.compose.ui.geometry.RoundRect(0f, 0f, size.width, size.height, r))
    }
    onDrawWithContent {
        drawContent()
        drawPath(corners, AureaColors.EditorCanvas)
    }
}

/** Topo: lote, camada ou projeto — segue a seleção. */
@Composable
internal fun TopBarHost(store: EditorStore, ui: EditorUi) {
    val size by remember { derivedStateOf { store.editingSelection.size } }
    val primary by remember { derivedStateOf { store.primary } }
    val id = primary
    val section = ui.panel
    when {
        // Omega conteúdo (área 06, P0-1): no modo de texto, a barra de estilo.
        store.textEditLayer != null && id != null -> TextStyleBar(store)
        // Segurar uma camada liga a seleção: a barra das ações de grupo já com 1.
        size >= 2 || (size >= 1 && store.layerSelectMode) -> BatchTopBar(store, ui)
        // Seção da camada aberta (redesenho 2026-09-29): `‹` + título centrado.
        id != null && section != null -> SectionTopBar(
            store, section, onBack = { ui.panel = null },
            // Omega painel: (área 04, P0-6) o ⋮ e o trailing que o painel aberto publica.
            moreEntries = com.aurea.aurea.editor.panels.PanelBarActions.more,
            trailing = { com.aurea.aurea.editor.panels.PanelBarActions.trailing?.invoke(this) },
        )
        id != null -> LayerTopBar(store, ui, id)
        else -> ProjectTopBar(store, ui)
    }
}


// 0.3.3 recursos: a altura escolhida na divisa (as mesmas chaves da 0.3.2).
private const val PREVIEW_PREFS = "aurea.editor.layout"
private const val PREVIEW_HEIGHT_KEY = "preview_height_dp"
// 20/12/2026: a altura do painel de baixo (alça), no mesmo arquivo de preferências.
private const val PANEL_HEIGHT_KEY = "panel_height_dp"

@Composable
internal fun TimelineHost(store: EditorStore, ui: EditorUi, modifier: Modifier, compactDock: Boolean = false,
    obscuredBottom: Float = 0f, floatingCurve: Boolean = false) {
    // A seleção amplia a timeline. A ficha de efeito ativa continua acessível.
    val selectingKeys = store.keySelectMode
    LaunchedEffect(selectingKeys) { if (selectingKeys && !store.hasOpenTimelineEffectEditor) ui.panel = null }
    // Modo "Selecionar várias camadas": o painel fecha e a timeline fica inteira.
    val pickingLayers = store.layerSelectMode
    LaunchedEffect(pickingLayers) { if (pickingLayers) ui.panel = null }
    Timeline(
        store = store,
        compact = ui.panel != null && !floatingCurve,
        // Doca aberta: fileira única só sem trilhas abertas nem escolha de
        // keyframes; o ícone do tipo abre as trilhas (timeline inteira).
        compactDock = compactDock && !floatingCurve,
        // 17/12 (pedido do dono, como no Alight): com qualquer painel aberto — também a curva
        // flutuante, que deixa a timeline inteira — tocar na régua só fecha o painel.
        panelOpen = ui.panel != null,
        onClosePanel = { ui.panel = null },
        // Redesenho 2026-09-29 (Efeitos.dc.html): uma camada escolhida = relógio
        // em caixa (e cabeçote em destaque); sem seleção, o sublinhado.
        timecodeStyle = if (store.editingSelection.size == 1) TimecodeStyle.Box else TimecodeStyle.Underline,
        // Omega timeline (área 03, P1-8): com o painel Velocidade, as alças do foco esticam a velocidade.
        speedHandles = ui.panel == EditorPanel.Speed ||
            // Omega painel: (área 04) a velocidade embutida do grupo também mostra as alças.
            LayerPanelState.speedPopout,
        onEmptyTap = {
            // Tocar no vazio: adicionando, fecha o adicionar; senão volta de uma vez à
            // timeline geral — fecha o painel E desseleciona (relatório #12: antes eram
            // dois toques, um para o painel e outro para a seleção).
            if (ui.adding) ui.adding = false
            else {
                ui.panel = null
                store.clearSelection()
            }
        },
        modifier = modifier.clipToBounds(),
        // 0.3.6: a camada escolhida fica à vista ACIMA do painel que cobre a timeline.
        obscuredBottom = obscuredBottom.dp,
        onKeyframeTap = { layer, key -> onKeyframeTapped(store, ui, layer, key) },
        onTrackTap = { layer, property, effect, param ->
            if (store.primary != layer) store.select(layer)
            openPanel(store, ui, when (property) {
                30 -> EditorPanel.Effects
                31, 44 -> EditorPanel.Effects
                32 -> EditorPanel.Audio
                33 -> EditorPanel.Text
                43, 49 -> EditorPanel.Mask
                34 -> EditorPanel.Vector
                35 -> EditorPanel.Shape
                36 -> EditorPanel.Particles
                37 -> EditorPanel.Element3D
                42 -> EditorPanel.Element3D   // parte da forma 3D (TrackProperty::ShapePart)
                39 -> EditorPanel.Speed
                48 -> EditorPanel.EditPoints   // keys de forma do contorno
                else -> EditorPanel.Transform
            })
            if (property == TrackProperty.VECTOR_PATH) {
                store.selectVectorPath(effect, param)
                EditPointsState.keysMode = true
            }
            if (property == TrackProperty.MASK_PARAM || property == TrackProperty.MASK_PATH) {
                store.maskEdit = effect
                store.maskDrawing = false
                store.maskPoint = -1
                store.timelineFocus = listOf(com.aurea.aurea.engine.TrackKey(property, effect, param))
            }
        },
    )
}

/**
 * Losango tocado (a timeline já chamou `selectKeyframe`): sem painel aberto
 * abre o editor de curva — ou Efeitos, se o keyframe é de parâmetro de efeito.
 * Com outro painel aberto só navega (A.01).
 */
private fun onKeyframeTapped(store: EditorStore, ui: EditorUi, layer: Long, key: KeyframeRow) {
    if (!store.canEditTimelineKeyframe(layer, key.property, key.effectIndex)) return
    if (store.primary != layer || store.editingSelection.size != 1) store.select(layer)
    val current = ui.panel
    // 0.3.1: keyframe de parâmetro de efeito abre o editor de curva (valor e
    // velocidade), como no iOS; só a malha (Mesh Warp) vai para Efeitos. Com o
    // painel de Efeitos aberto o toque também abre a curva (antes não fazia nada).
    if (current != null && current != EditorPanel.Curve && current != EditorPanel.Effects) return
    if (key.property == TrackProperty.MESH_WARP) {
        openPanel(store, ui, EditorPanel.Effects)
        return
    }
    // Correção #5 (0.4.4): marca sem trecho (a trilha tem 1 keyframe visível) não abre a
    // curva — antes abria e o editor fechava na hora com o aviso. Como no iOS (keyTap),
    // a curva só abre com trecho; aqui fica o aviso, sem o painel piscar.
    val frame = store.queryDetail(layer)?.timelineFrame(key.time) ?: store.playhead
    val target = com.aurea.aurea.engine.TrackKey(key.property, key.effectIndex, key.paramIndex)
    if (store.keyframeNavigation(layer, target, frame)?.hasSegment != true) {
        if (current != EditorPanel.Curve) store.toastText(R.string.pn_curve_need_two_keys)
        return
    }
    openPanel(store, ui, EditorPanel.Curve)
}

/**
 * A zona do painel contextual (`ContextSheet` da A.01): borda superior de
 * 1 dp e, sem título, a faixa vazia de 12 dp. Com painel aberto, o próprio
 * painel desenha o cabeçalho "‹ Título" dentro da área.
 */
@Composable
/**
 * [chrome] = a folha do tablet/celular (cantos, fio e puxador). O Aurea PC passa
 * `false`: lá o inspetor é um painel fixo, e a moldura é do layout dele.
 */
internal fun ContextArea(store: EditorStore, ui: EditorUi, content: SheetContent, modifier: Modifier, chrome: Boolean = true,
    retainedPanel: EditorPanel? = null,
    // 20/12/2026: a alça que ajusta a altura do painel (só o painel por cima da timeline no celular).
    resize: PanelResize? = null) {
    // Omega adicionar (área 08, P0-1): adicionando, a barra continua no lugar.
    if (content == SheetContent.AddBar || content == SheetContent.Adding) {
        AddBar(store, ui, modifier)
        return
    }
    val panel = retainedPanel ?: ui.panel
    // 0.4.1 (mockup "interface 03"): a folha do inspetor — cantos de cima de 28, fundo
    // #0E0E10, fio de 16 % e o puxador de 34 × 4 no topo.
    val sheetShape = androidx.compose.foundation.shape.RoundedCornerShape(topStart = 28.dp, topEnd = 28.dp)
    val latestResize by rememberUpdatedState(resize)
    Box(if (resize != null) modifier.panelResizeDrag { latestResize } else modifier) {
    // Visual do AUREA: a folha solta da borda; na camada, a fileira de corte fica fora dela e a
    // própria grade desenha a folha ([LayerPanel]).
    val loose = chrome && AureaSkin.on
    Column(
        if (loose) Modifier.fillMaxSize().background(AureaColors.EditorCanvas)
        else if (chrome) Modifier.fillMaxSize()
            .clip(sheetShape)
            .background(AureaColors.EditorPanel)
            .border(1.dp, androidx.compose.ui.graphics.Color.White.copy(alpha = 0.16f), sheetShape)
            .padding(top = 8.dp)
        else Modifier.fillMaxSize(),
    ) {
        // Real Camera ligada: os controles saem da prévia e ficam aqui.
        if (realCameraShowing(store)) {
            Box(if (loose) Modifier.fillMaxSize().looseSheet() else Modifier.fillMaxSize()) { RealCameraPanel(store, Modifier.fillMaxSize()) }
            return@Column
        }
        // 0.4.1 (mockup "interface 03"): a ferramenta entra deslizando da direita por cima
        // das ferramentas da camada, e o ‹ volta deslizando (iOS, ~300 ms).
        val showPanel = (content == SheetContent.Panel || content == SheetContent.Curve) && panel != null
        val reduce = com.aurea.aurea.effects.rememberReduceMotion()
        // UI v2: a gravação do dono no AM mostra a troca inteira em ~0,12 s (35,46 → 35,58 s).
        val slideMs = if (amFlowOn) PANEL_SLIDE_MS else 300
        androidx.compose.animation.AnimatedContent(
            targetState = showPanel,
            modifier = Modifier.fillMaxSize(),
            transitionSpec = {
                if (reduce) androidx.compose.animation.EnterTransition.None togetherWith androidx.compose.animation.ExitTransition.None
                else if (targetState) androidx.compose.animation.slideInHorizontally(androidx.compose.animation.core.tween(slideMs)) { it } togetherWith
                    androidx.compose.animation.slideOutHorizontally(androidx.compose.animation.core.tween(slideMs)) { -it / 3 }
                else androidx.compose.animation.slideInHorizontally(androidx.compose.animation.core.tween(slideMs)) { -it / 3 } togetherWith
                    androidx.compose.animation.slideOutHorizontally(androidx.compose.animation.core.tween(slideMs)) { it }
            },
            label = "inspector.page",
        ) { panelPage ->
            val shown = if (panelPage) panel else null
            if (panelPage && shown != null) {
                PanelContent(
                    store = store,
                    panel = shown,
                    onClose = { ui.panel = null },
                    onOpenPanel = { openPanel(store, ui, it) },
                    onOpenEffectsBrowser = { ui.effectsBrowser = true },
                    modifier = if (loose) Modifier.fillMaxSize().looseSheet() else Modifier.fillMaxSize(),
                    alwaysHeader = retainedPanel != null,
                )
            } else if (!panelPage) {
                val tools = content == SheetContent.Dock || content == SheetContent.Panel || content == SheetContent.Curve
                Column(if (loose && !tools) Modifier.fillMaxSize().looseSheet() else Modifier.fillMaxSize()) {
                    if (chrome && !EditorTimelineRefresh.enabled) Spacer(Modifier.height(ShellDims.SheetHandle))
                    SheetBody {
                        when (content) {
                            SheetContent.Adding -> AddLayerPanel(store, ui)
                            SheetContent.Batch -> MultiSelectionPanel(store, ui)
                            SheetContent.Panel, SheetContent.Curve, SheetContent.Dock -> {
                                val id by remember { derivedStateOf { store.primary } }
                                // Omega painel: (área 04) o painel da camada da referência (LayerPanel.kt).
                                id?.let { LayerPanel(store, ui, it) }
                            }
                            else -> StageHint()
                        }
                    }
                }
            }
        }
    }
    if (chrome && resize != null) PanelResizeGrabber(resize)
    else if (chrome && !loose) Box(
        Modifier.align(Alignment.TopCenter).padding(top = 3.dp).size(34.dp, 4.dp)
            .clip(androidx.compose.foundation.shape.RoundedCornerShape(2.dp))
            .background(androidx.compose.ui.graphics.Color.White.copy(alpha = 0.22f)),
    )
    }
}

/** A folha solta: 8 dp dos lados, 6 embaixo, cantos redondos. */
private fun Modifier.looseSheet(): Modifier =
    padding(start = 8.dp, top = 8.dp, end = 8.dp, bottom = 6.dp).clip(AureaSkin.Sheet).background(AureaSkin.panel)

@Composable
private fun ColumnScope.SheetBody(content: @Composable () -> Unit) {
    Box(Modifier.weight(1f).fillMaxWidth()) { content() }
}

/** Véu de trabalho (importando…): bloqueia o toque e diz o que está havendo. */
@Composable
private fun BusyOverlay(store: EditorStore) {
    val message = store.busyMessage ?: return
    Box(
        Modifier
            .fillMaxSize()
            .background(ShellColors.BusyVeil)
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    down.consume()
                }
            },
        contentAlignment = Alignment.Center,
    ) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            ActivityIndicator()
            Spacer(Modifier.height(12.dp))
            Text(message, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)))
        }
    }
}

@Composable
private fun ShellSheets(store: EditorStore, ui: EditorUi) {
    val dismiss = { ui.sheet = null }
    when (ui.sheet) {
        // Omega chrome (área 02, P0-6/P1-1): o ⋮ da camada e o Copiar e colar são
        // menus ancorados nos próprios botões; o menu da engrenagem saiu (o ⚙ abre
        // os Ajustes direto, e o que era dele mora em "Mais do AUREA").
        ShellSheet.LayerMenu, ShellSheet.CopyPaste -> LaunchedEffect(Unit) { ui.sheet = null }
        ShellSheet.TimelineMenu, ShellSheet.ProjectSettings -> ProjectSettingsSheet(store, ui, dismiss)
        ShellSheet.SearchLayers -> SearchLayersSheet(store, dismiss)
        ShellSheet.CommandSearch -> CommandSearchSheet(store, ui, dismiss)
        ShellSheet.GoToTime -> {
            val fps = store.project.fps
            val seconds = remember { "%.2f".format(java.util.Locale.ROOT, store.playhead / (if (fps > 0f) fps else 30f)) }
            GoToTimeDialog(seconds, fps, onSeek = { store.seek(it) }, onDismiss = dismiss)
        }
        ShellSheet.RenameLayer -> {
            val id = store.primary
            val name = store.editingLayers.firstOrNull { it.id == id }?.name.orEmpty()
            if (id == null) {
                LaunchedEffect(Unit) { ui.sheet = null }
            } else {
                AureaNamePrompt(
                    title = stringResource(R.string.editor_nome_camada),
                    initial = name,
                    onConfirm = { store.renameLayer(id, it) },
                    onDismiss = dismiss,
                )
            }
        }
        null -> {}
    }
}

/** Tela cheia de verdade: some a barra de status e a de navegação (immersiveSticky). */
@Composable
private fun ImmersiveMode(fullscreen: Boolean) {
    val view = LocalView.current
    DisposableEffect(fullscreen) {
        val window = view.context.findActivity()?.window
        val controller = window?.let { WindowCompat.getInsetsController(it, view) }
        if (controller != null) {
            if (fullscreen) {
                controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                controller.hide(WindowInsetsCompat.Type.systemBars())
            } else {
                controller.show(WindowInsetsCompat.Type.systemBars())
            }
        }
        onDispose {
            // Saiu do editor em tela cheia: devolve as barras do sistema.
            if (fullscreen) controller?.show(WindowInsetsCompat.Type.systemBars())
        }
    }
}

private tailrec fun Context.findActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> baseContext.findActivity()
    else -> null
}

// =============================================================================
// A superfície do motor
// =============================================================================

/**
 * A superfície do preview. O vídeo vai do motor direto para ela (Vulkan);
 * nenhum pixel passa pelo Compose. Sem `update`: recompor quem a contém não
 * toca nela.
 */
@Composable
fun PreviewSurface(store: EditorStore, modifier: Modifier = Modifier) {
    AndroidView(
        factory = { ctx ->
            SurfaceView(ctx).apply {
                holder.addCallback(object : SurfaceHolder.Callback {
                    override fun surfaceCreated(holder: SurfaceHolder) {
                        val f = holder.surfaceFrame
                        store.attachSurface(holder.surface, f.width().coerceAtLeast(1), f.height().coerceAtLeast(1))
                    }

                    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                        store.resizeSurface(holder.surface, width, height)
                    }

                    override fun surfaceDestroyed(holder: SurfaceHolder) {
                        store.detachSurface(holder.surface)
                    }
                })
            }
        },
        modifier = modifier,
    )
}

/** 1.1.6: o que a barra de várias camadas cobre embaixo da timeline (42 + 6 + folga). */
private const val MULTI_SELECT_BAR_COVER = 56f

/** UI v2: duração da troca lateral entre a grade da camada e um painel. */
private const val PANEL_SLIDE_MS = 150
