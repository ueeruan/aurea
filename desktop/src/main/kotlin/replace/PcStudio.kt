package com.aurea.aurea.editor

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.TooltipArea
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusManager
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.isAltPressed
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.isShiftPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerIcon
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.layout
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.zIndex
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.TransformTab
import com.aurea.aurea.editor.timeline.TimelinePlatform
import com.aurea.aurea.editor.timeline.TimelineZoomRequests
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.Screen
import com.aurea.aurea.state.UI_MODE_COMPOSITION
import com.aurea.aurea.state.UI_MODE_EDIT
import com.aurea.aurea.ui.ds.AnchoredMenu
import com.aurea.aurea.ui.ds.AureaSurfaceTone
import com.aurea.aurea.ui.ds.MenuEntry
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.aurea.editor.PcDock.Panel
import com.aurea.pc.PcApp
import com.aurea.pc.PcBack
import com.aurea.pc.PcToasts

/**
 * A EDIÇÃO no Aurea PC: as mesmas barras, painéis e faixas do celular
 * (StudioScreen.kt), arrumadas para a janela deitada:
 *
 *   ┌──────────────── barra do projeto / da camada ─────────────────┐
 *   │ biblioteca │          prévia             │ controles │ ferram. │
 *   ├──── ferramentas de corte · Cortar | Animar · zoom ─────────────┤
 *   └──── faixas (Cortar) ou camadas e keyframes (Animar) ───────────┘
 *
 * Cortar é o jeito dos editores de vídeo (tesoura, ripple, roll, slip, slide);
 * Animar, o dos de animação (propriedades, keyframes e gráficos), no mesmo projeto.
 * As divisórias se arrastam e ficam guardadas. Ligada por [PcStudio.install].
 */
object PcStudio {
    /** A tela aberta: os atalhos abrem painéis por ela. */
    internal var ui: EditorUi? = null

    /** Ligada pelo Main.kt; na interface do iPad fica desligada e a Edição é a do tablet. */
    private var installed = false

    fun install() {
        installed = true
        com.aurea.aurea.ui.platform.PlatformFeatures.newProjectUiMode = UI_MODE_EDIT
        TimelinePlatform.resizeCursor = PointerIcon(java.awt.Cursor(java.awt.Cursor.E_RESIZE_CURSOR))
        PlatformStudio.layout = { store, ui, slots -> StudioLayout(store, ui, slots) }
        PlatformStudio.tip = { tag, label, content -> StudioTooltip(tag, label, content) }
        PlatformStudio.onShell = { PcBack.markBase() }
        PlatformStudio.shift = { store, up -> shift(store, up) }
        PlatformStudio.reveal = R.string.pc_exp_folder to { uri -> uri.path?.let { com.aurea.pc.PcIntents.reveal(java.io.File(it)) } }
        PlatformStudio.resultVideo = { uri, modifier -> ResultPoster(uri, modifier) }
        PlatformStudio.clipMenu = { store, id, onDismiss -> ClipMenu(store, id, onDismiss) }
        PlatformStudio.onOpen = { store, layer -> ui?.let { openLayer(store, it, layer) } }
    }

    internal fun active(store: EditorStore) = installed && store.screen == Screen.Editor && store.uiMode == UI_MODE_EDIT && !store.sceneEditor

    /** Duplo clique: entra no grupo, edita o texto, abre o painel das outras. */
    private fun openLayer(store: EditorStore, ui: EditorUi, layer: LayerRow) {
        if (store.playing) store.pause()
        when {
            layer.kind == LayerType.Group.kind -> store.openPrecomp(layer.id)
            layer.locked -> Unit
            layer.kind == LayerType.Text.kind -> { StudioRequests.textTab = 0; openPanel(store, ui, EditorPanel.Text); store.openTextEdit() }
            layer.kind == LayerType.Audio.kind -> { StudioRequests.fades = false; openPanel(store, ui, EditorPanel.Audio) }
            layer.adjustment -> openPanel(store, ui, EditorPanel.Effects)
            else -> openPanel(store, ui, EditorPanel.Transform)
        }
    }

    /** Esc tratado antes de quem tem o foco: fora da Edição, escrevendo texto ou numa tela interna. */
    /** Esc na tela do vídeo pronto: volta para a edição. */
    fun closeResult(store: EditorStore): Boolean {
        val ui = ui?.takeIf { it.exporting && active(store) } ?: return false
        if (store.exporter.busy || store.exporter.state.phase != com.aurea.aurea.state.ExportPhase.Done) return false
        store.exporter.reset()
        ui.exporting = false
        return true
    }

    fun escapeNow(store: EditorStore) = !active(store) || PcBack.inner || store.textEditLayer != null && !FontBrowserRequest.open

    private fun toggle(store: EditorStore, panel: EditorPanel) {
        val ui = ui ?: return
        if (store.primary == null) return
        if (ui.panel == panel) ui.panel = null else openPanel(store, ui, panel)
    }

    private fun transform(store: EditorStore, tab: TransformTab) {
        val ui = ui ?: return
        val kind = store.detail?.kind ?: return
        if (kind == LayerType.Audio.kind) return
        StudioRequests.transformTab = tab
        if (ui.panel != EditorPanel.Transform) openPanel(store, ui, EditorPanel.Transform)
    }

    /** Altura das faixas escolhida no teclado (Shift + = e Shift + −, como no Premiere); nula = pela quantidade de faixas. */
    private var rowChoice by mutableStateOf<Int?>(null)
    /** No modo Animar cada camada tem a linha dela: a conta é pelas camadas. */
    internal fun layerLevel(layers: Int): Int = rowChoice ?: if (layers <= 6) 2 else if (layers <= 12) 1 else 0
    private var counted: List<LayerRow>? = null
    private var tracks = 0
    internal fun rowLevel(store: EditorStore): Int = rowChoice ?: run {
        val layers = store.layers
        if (counted !== layers) { tracks = PcCut.tracks(store).let { maxOf(it.videoTop, it.audioTop) }; counted = layers }
        if (tracks <= 3) 2 else if (tracks <= 6) 1 else 0
    }

    /** Pedido de abrir/fechar as propriedades de camadas no modo Animar (tecla U). */
    internal val reveal = kotlinx.coroutines.flow.MutableSharedFlow<List<Long>>(extraBufferCapacity = 4)

    /** J e L repetidos: −4 a 4 vezes a velocidade; 0 = parado ou tocando normal. */
    internal var shuttle by mutableIntStateOf(0)

    private fun shuttle(store: EditorStore, direction: Int) {
        val now = if (shuttle != 0) shuttle else if (store.playing) 1 else 0
        val next = if (now * direction <= 0) direction else (now * 2).coerceIn(-4, 4)
        if (next == 1) { shuttle = 0; if (!store.playing) store.play() } else { if (store.playing) store.pause(); shuttle = next }
    }

    /** O clipe da frente no cabeçote (o escolhido, se estiver embaixo dele). */
    private fun clipHere(store: EditorStore): LayerRow? {
        val here = store.layers.filter { store.playhead >= it.startFrame && store.playhead < it.endFrame && !it.locked }
        return here.firstOrNull { it.id == store.primary } ?: here.firstOrNull { it.kind != LayerType.Audio.kind } ?: here.firstOrNull()
    }

    private fun rippleTrim(store: EditorStore, start: Boolean) {
        if (store.playing) store.pause()
        val clip = clipHere(store) ?: return
        store.beginGesture("aparar")
        val at = store.playhead
        if (store.trimToPlayhead(clip.id, start, live = false)) studioRipple(store, clip, if (start) at else clip.startFrame, if (start) clip.endFrame else at)
        store.endGesture()
        if (start) store.seek(clip.startFrame)
    }

    /** Os atalhos da Edição: os comuns e os do modo da timeline. Falso = vale o atalho geral. */
    fun key(e: KeyEvent, store: EditorStore): Boolean {
        if (!active(store)) return false
        val ctrl = e.isCtrlPressed
        val shift = e.isShiftPressed
        val alt = e.isAltPressed
        val plain = !ctrl && !shift && !alt
        if (shuttle != 0 && plain && (e.key == Key.Spacebar || e.key == Key.K)) { shuttle = 0; return true }
        val layer = store.layers.firstOrNull { it.id == store.primary }
        val erase = e.key == Key.Delete || e.key == Key.Backspace
        if (!PcPanelLayout.animate) {
            val gap = PlatformStudio.gap
            if (erase && gap != null && store.selection.isEmpty()) { PlatformStudio.gap = null; studioCloseGap(store, gap); return true }
            // As faixas que a tela mostra entram no projeto antes de cortar, apagar, colar ou duplicar.
            if (erase || plain && (e.key == Key.Q || e.key == Key.W) || ctrl && e.key in trackEdits) store.arrangeTracks()
        }
        when {
            e.key == Key.F4 && plain -> { PcPanelLayout.animate = !PcPanelLayout.animate; PcPanelLayout.save() }
            ctrl && e.key == Key.I -> { PcLibraryState.tab = PcLib.Media; PcBin.pick(audio = false) }
            ctrl && e.key == Key.E -> store.assistantPanel = "export"
            ctrl && shift && e.key == Key.G -> layer?.takeIf { it.kind == LayerType.Group.kind }?.let { store.ungroupPrecomp(it.id) }
            ctrl && e.key == Key.G -> if (store.selection.isNotEmpty()) { store.changeLayerSelectMode(false); store.precompose() }
            ctrl && !shift && e.key == Key.B -> store.splitAtPlayhead()
            ctrl && e.key == Key.RightBracket -> shift(store, up = true)
            ctrl && e.key == Key.LeftBracket -> shift(store, up = false)
            shift && !ctrl && (e.key == Key.Equals || e.key == Key.NumPadAdd) -> rowChoice = (rowLevel(store) + 1).coerceAtMost(3)
            shift && !ctrl && (e.key == Key.Minus || e.key == Key.NumPadSubtract) -> rowChoice = (rowLevel(store) - 1).coerceAtLeast(0)
            ctrl && (e.key == Key.Equals || e.key == Key.NumPadAdd) -> TimelineZoomRequests.request(1.5f)
            ctrl && (e.key == Key.Minus || e.key == Key.NumPadSubtract) -> TimelineZoomRequests.request(1f / 1.5f)
            alt && !ctrl && (e.key == Key.DirectionLeft || e.key == Key.DirectionRight) -> layer?.takeIf { !it.locked && store.selection.size == 1 }?.let {
                if (store.playing) store.pause()
                val by = (if (shift) 10 else 1) * if (e.key == Key.DirectionLeft) -1 else 1
                studioMoveTo(store, it, (it.startFrame + by).coerceAtLeast(0))
            }
            e.key == Key.Backslash && !ctrl || shift && !ctrl && e.key == Key.Z -> TimelineZoomRequests.fit()
            plain && e.key == Key.E -> toggle(store, EditorPanel.Effects)
            plain && e.key == Key.F -> ui?.let { it.fullscreen = !it.fullscreen }
            !plain -> return false
            PcPanelLayout.animate -> when (e.key) {
                Key.P -> transform(store, TransformTab.Mover)
                Key.S -> transform(store, TransformTab.Escalar)
                Key.R -> transform(store, TransformTab.Girar)
                Key.A -> transform(store, TransformTab.Pivo)
                Key.T -> if (layer != null && layer.kind != LayerType.Audio.kind) toggle(store, EditorPanel.Appearance)
                Key.U -> if (store.selection.isNotEmpty()) reveal.tryEmit(store.selection.toList())
                else -> return false
            }
            else -> {
                val tool = tools.firstOrNull { it.key == e.key }
                when {
                    tool != null -> TimelinePlatform.tool = tool.tool
                    e.key == Key.J -> shuttle(store, -1)
                    e.key == Key.L -> shuttle(store, 1)
                    e.key == Key.K -> if (store.playing) store.pause()
                    e.key == Key.Q -> rippleTrim(store, start = true)
                    e.key == Key.W -> rippleTrim(store, start = false)
                    e.key == Key.D -> clipHere(store)?.let { store.select(it.id) }
                    e.key == Key.S -> snap(store)
                    // A área de trabalho só aparece em Animar: aqui estas teclas não a mudam escondido.
                    e.key == Key.I || e.key == Key.O -> Unit
                    else -> return false
                }
            }
        }
        return true
    }

    private val trackEdits = setOf(Key.K, Key.B, Key.X, Key.V, Key.D)

    /** Sobe ou desce: a ordem das camadas em Animar, a faixa em Cortar. */
    internal fun shift(store: EditorStore, up: Boolean) {
        if (PcPanelLayout.animate) aeShift(store, up)
        else store.layers.firstOrNull { it.id == store.primary && !it.locked }?.let { PcCut.shift(store, it.id, up) }
    }

    internal fun snap(store: EditorStore) {
        store.snapping = !store.snapping
        PcToasts.show(PcApp.context.getString(if (store.snapping) R.string.pc_snap_on else R.string.pc_snap_off), false)
    }

    internal class Tool(val tool: TimelinePlatform.CutTool, val icon: EditIcon, val label: Int, val key: Key, val letter: String)
    internal val tools = listOf(
        Tool(TimelinePlatform.CutTool.Select, EditIcon.Select, R.string.pc_tool_select, Key.V, "V"),
        Tool(TimelinePlatform.CutTool.Track, EditIcon.TrackForward, R.string.pc_tool_track, Key.A, "A"),
        Tool(TimelinePlatform.CutTool.Razor, EditIcon.Razor, R.string.pc_tool_razor, Key.C, "C"),
        Tool(TimelinePlatform.CutTool.Ripple, EditIcon.Ripple, R.string.pc_tool_ripple, Key.B, "B"),
        Tool(TimelinePlatform.CutTool.Roll, EditIcon.Roll, R.string.pc_tool_roll, Key.N, "N"),
        Tool(TimelinePlatform.CutTool.Slip, EditIcon.Slip, R.string.i18n_clip_slip, Key.Y, "Y"),
        Tool(TimelinePlatform.CutTool.Slide, EditIcon.Slide, R.string.i18n_clip_slide, Key.U, "U"),
        Tool(TimelinePlatform.CutTool.Stretch, EditIcon.Speed, R.string.pc_tool_stretch, Key.X, "X"),
    )

    /** O atalho de cada botão, pela etiqueta dele. */
    internal val keys = mapOf(
        "studio.undo" to "Ctrl+Z", "studio.redo" to "Ctrl+Shift+Z", "studio.play" to "Space", "studio.prev" to "←", "studio.next" to "→",
        "studio.marker" to "M", "studio.export" to "Ctrl+E", "studio.quick.up" to "Ctrl+]", "studio.quick.down" to "Ctrl+[",
        "studio.quick.cutStart" to "Q", "studio.quick.cutEnd" to "W", "studio.quick.split" to "Ctrl+K", "studio.quick.moveHere" to "[",
        "studio.quick.duplicate" to "Ctrl+D", "studio.quick.delete" to "Delete", "studio.panel.back" to "Esc", "studio.layer.back" to "Esc",
    )
}

/**
 * Projetos feitos antes da Edição abrem nela na primeira vez neste computador;
 * depois vale a interface que o projeto tem salva (⋯ troca para a Composição).
 */
@Composable
fun PcStudioAdopt(store: EditorStore) {
    val path = store.project.path
    LaunchedEffect(store.screen, path) {
        if (store.screen != Screen.Editor || path == null) return@LaunchedEffect
        kotlinx.coroutines.delay(250)
        val prefs = PcApp.context.getSharedPreferences("pc_studio", android.content.Context.MODE_PRIVATE)
        val key = "seen." + path.lowercase()
        if (prefs.getBoolean(key, false)) return@LaunchedEffect
        prefs.edit().putBoolean(key, true).apply()
        if (store.uiMode == UI_MODE_COMPOSITION && store.layers.isNotEmpty()) store.setUiMode(UI_MODE_EDIT, announce = false)
    }
}

/** Clicar na prévia ou nas faixas tira o foco de um campo de texto: os atalhos voltam a valer. */
private fun Modifier.releasesTextFocus(store: EditorStore, focus: FocusManager) = pointerInput(store, focus) {
    awaitPointerEventScope {
        while (true) if (awaitPointerEvent(PointerEventPass.Initial).type == PointerEventType.Press && store.textEditLayer == null) focus.clearFocus()
    }
}

@Composable
private fun StudioLayout(store: EditorStore, ui: EditorUi, s: StudioSlots) {
    DisposableEffect(ui) {
        PcStudio.ui = ui
        onDispose { if (PcStudio.ui === ui) PcStudio.ui = null; PcStudio.shuttle = 0 }
    }
    val layout = PcPanelLayout
    val density = LocalDensity.current.density
    // Quem pede "adicionar" ou a galeria de efeitos (menus, botões do celular) abre a aba da biblioteca.
    LaunchedEffect(PcLibraryState.effects) { if (PcLibraryState.effects) { PcLibraryState.tab = PcLib.Effects; PcLibraryState.effects = false } }
    LaunchedEffect(ui.adding) { if (ui.adding) { PcLib.of(ui.addTab)?.let { PcLibraryState.tab = it }; ui.adding = false } }
    // Os controles da camada escolhida já aparecem; fechar com Esc vale até escolher outra.
    LaunchedEffect(s.layer?.id) {
        val layer = s.layer ?: return@LaunchedEffect
        if (ui.panel != null || store.layerSelectMode) return@LaunchedEffect
        ui.panel = when {
            layer.adjustment -> EditorPanel.Effects
            layer.kind == LayerType.Audio.kind -> EditorPanel.Audio
            else -> EditorPanel.Transform
        }
    }
    Shuttle(store)
    // As quatro partes da tela; cada uma pode estar numa janela própria (PcDock.kt).
    val stage: @Composable () -> Unit = {
        val focus = LocalFocusManager.current
        PcDropTarget(store, Modifier.fillMaxSize().onGloballyPositioned { PcBin.stage = it.boundsInRoot() }, onFiles = { uris, _ -> PcBin.place(store, uris) }) {
            Column(Modifier.fillMaxSize()) {
                s.preview(Modifier.fillMaxWidth().weight(1f).releasesTextFocus(store, focus))
                Box { s.playBar(); PcGrip(Panel.Preview, Modifier.align(androidx.compose.ui.BiasAlignment(-0.5f, 0f))) }
            }
        }
    }
    val library: @Composable () -> Unit = {
        Box { PcLibraryColumn(store, ui, Modifier.fillMaxSize()); PcGrip(Panel.Library, Modifier.align(Alignment.TopCenter).padding(start = 66.dp)) }
    }
    val controls: @Composable () -> Unit = {
        Box {
            Row(Modifier.fillMaxSize().background(AureaColors.EditorPanel)) {
                Column(Modifier.weight(1f).fillMaxHeight()) {
                    if (s.panelOpen) { if (!s.texting) s.panelBar(); s.panel(Modifier.fillMaxWidth().weight(1f)) }
                    else Box(Modifier.fillMaxSize().padding(28.dp), contentAlignment = Alignment.Center) {
                        Text(stringResource(R.string.pc_controls_empty), color = AureaColors.Muted, fontSize = 12.5.sp, textAlign = androidx.compose.ui.text.style.TextAlign.Center)
                    }
                }
                if (s.layer != null && !s.texting) s.tools(Modifier.width(68.dp).fillMaxHeight())
            }
            PcGrip(Panel.Controls, Modifier.align(Alignment.TopCenter))
        }
    }
    val lanes: @Composable (Modifier) -> Unit = { modifier ->
        val focus = LocalFocusManager.current
        PcDropTarget(store, modifier.releasesTextFocus(store, focus).onGloballyPositioned { PcBin.lanes = it.boundsInRoot() },
            onFiles = { uris, at -> PcBin.dropAt(store, uris, at) }) {
            com.aurea.aurea.ui.i18n.KeepLtr {
                if (layout.animate) PcAeTimeline(store, ui, Modifier.fillMaxSize().background(AureaColors.EditorPanel)) else PcCutTimeline(store, Modifier.fillMaxSize())
            }
        }
    }
    val stageOut = PcDock.isOut(Panel.Preview)
    val libraryOut = PcDock.isOut(Panel.Library)
    val controlsOut = PcDock.isOut(Panel.Controls)
    val lanesOut = PcDock.isOut(Panel.Timeline)
    // Prévia numa janela dela: a tela cheia é naquele monitor.
    LaunchedEffect(ui.fullscreen, stageOut) { if (ui.fullscreen && stageOut) { ui.fullscreen = false; PcDock.fill(Panel.Preview) } }
    val full = ui.fullscreen && !stageOut
    BoxWithConstraints(Modifier.fillMaxSize()) {
        val totalW = maxWidth.value
        val totalH = maxHeight.value
        val top = full || !stageOut || !libraryOut || !controlsOut
        Column(Modifier.fillMaxSize()) {
            if (!full) Box(Modifier.fillMaxWidth().height(if (s.texting) 52.dp else 50.dp).zIndex(if (s.texting) 2f else 0f)) {
                if (s.texting) s.textBar() else s.topBar()
            }
            if (top) Row(Modifier.fillMaxWidth().weight(if (full || lanesOut) 1f else layout.studioTop)) {
                if (!full && !libraryOut) {
                    Box(if (stageOut) Modifier.weight(1f).fillMaxHeight() else Modifier.width(layout.studioLeft.coerceAtMost(totalW * 0.32f).dp).fillMaxHeight()) { library() }
                    if (!stageOut) PcSplitter(vertical = true) { dx -> layout.studioLeft = (layout.studioLeft + dx / density).coerceIn(280f, (totalW * 0.32f).coerceAtLeast(280f)) }
                }
                if (!stageOut) Box(Modifier.weight(1f).fillMaxHeight()) { stage() }
                if (!full && !controlsOut) {
                    if (!stageOut || !libraryOut) PcSplitter(vertical = true) { dx -> layout.studioSide = (layout.studioSide - dx / density).coerceIn(340f, (totalW * 0.36f).coerceAtLeast(340f)) }
                    Box(if (stageOut && libraryOut) Modifier.weight(1f).fillMaxHeight() else Modifier.width(layout.studioSide.coerceAtMost(totalW * 0.36f).dp).fillMaxHeight()) { controls() }
                }
            }
            if (!lanesOut) {
                if (!full) {
                    if (top) PcSplitter(vertical = false) { dy -> layout.studioTop = (layout.studioTop + dy / density / (totalH - 100f)).coerceIn(0.25f, 0.8f) }
                    CutBar(store)
                    if (!layout.animate) s.levels()
                }
                // Em tela cheia a timeline continua montada, fora da tela: volta no mesmo zoom e posição.
                lanes(if (full) Modifier.parked() else Modifier.fillMaxWidth().weight(if (top) 1f - layout.studioTop else 1f))
            } else if (!top) Box(Modifier.weight(1f))
        }
        if (layout.animate) {
            PcMaskRigHost(store, ui, totalW, totalH)
            PcShapeTreeHost(store, totalW, totalH)
        }
        PcBinGhost()
    }
    if (libraryOut) PcFloating(store, Panel.Library) { library() }
    if (stageOut) PcFloating(store, Panel.Preview) { stage() }
    if (controlsOut) PcFloating(store, Panel.Controls) { controls() }
    if (lanesOut) PcFloating(store, Panel.Timeline) {
        Column(Modifier.fillMaxSize()) {
            CutBar(store)
            if (!layout.animate) s.levels()
            lanes(Modifier.fillMaxWidth().weight(1f))
        }
    }
}

/** J e L acelerados: o cabeçote anda no relógio da tela, para trás ou 2 e 4 vezes mais rápido. */
@Composable
private fun Shuttle(store: EditorStore) {
    val rate = PcStudio.shuttle
    LaunchedEffect(rate) {
        if (rate == 0) return@LaunchedEffect
        val from = store.playhead
        val last = (store.project.durationFrames - 1).coerceAtLeast(0)
        val fps = store.project.fps.toFloat().takeIf { it > 0f } ?: 30f
        val start = androidx.compose.runtime.withFrameNanos { it }
        store.scrubStart(from)
        try {
            while (true) {
                val at = from + ((androidx.compose.runtime.withFrameNanos { it } - start) / 1e9f * fps * rate).toInt()
                store.scrubTo(at.coerceIn(0, last))
                if (at <= 0 && rate < 0 || at >= last && rate > 0) break
            }
            PcStudio.shuttle = 0
        } finally { store.scrubEnd() }
    }
}

/** Entre a prévia e a timeline: as ferramentas de corte, o modo e o zoom. */
@Composable
private fun CutBar(store: EditorStore) {
    val animate = PcPanelLayout.animate
    val some = store.selection.isNotEmpty()
    Box(Modifier.fillMaxWidth().height(42.dp).background(AureaColors.EditorBar).padding(horizontal = 8.dp)) {
        Row(Modifier.align(Alignment.CenterStart), verticalAlignment = Alignment.CenterVertically) {
            if (!animate) {
                PcStudio.tools.forEach { t -> BarTool(t.icon, stringResource(t.label), t.letter, on = TimelinePlatform.tool == t.tool) { TimelinePlatform.tool = t.tool } }
                BarLine()
            }
            BarTool(EditIcon.SplitHere, stringResource(R.string.pc_sc_split), "Ctrl+K", some) { if (!animate) store.arrangeTracks(); store.splitAtPlayhead() }
            BarTool(EditIcon.Duplicate, stringResource(R.string.pc_sc_duplicate), "Ctrl+D", some) { if (!animate) store.arrangeTracks(); store.duplicateLayers() }
            BarTool(EditIcon.MoveUp, stringResource(R.string.studio_up), "Ctrl+]", some) { PcStudio.shift(store, up = true) }
            BarTool(EditIcon.MoveDown, stringResource(R.string.studio_down), "Ctrl+[", some) { PcStudio.shift(store, up = false) }
            BarTool(EditIcon.Delete, stringResource(R.string.pc_sc_delete), "Delete", some) { if (!animate) store.arrangeTracks(); store.deleteLayers() }
            BarTool(EditIcon.Extract, stringResource(R.string.pc_sc_ripple_delete), "Shift+Delete", some) { if (!animate) store.arrangeTracks(); store.deleteLayers(ripple = true) }
            BarLine()
            BarTool(EditIcon.Snap, stringResource(R.string.i18n_snapping), if (animate) "" else "S", on = store.snapping) { PcStudio.snap(store) }
            if (animate) CurveEditorButton(store)
        }
        Row(Modifier.align(Alignment.Center).clip(RoundedCornerShape(9.dp)).background(AureaColors.EditorRowPill).padding(2.dp)) {
            listOf(false to R.string.pc_mode_cut, true to R.string.pc_mode_animate).forEach { (value, label) ->
                val on = animate == value
                Text(stringResource(label), color = if (on) AureaColors.OnAccent else AureaColors.Muted, fontSize = 12.5.sp, fontWeight = FontWeight.SemiBold,
                    modifier = Modifier.clip(RoundedCornerShape(7.dp)).background(if (on) AureaColors.Accent else androidx.compose.ui.graphics.Color.Transparent)
                        .semantics { selected = on }.tocavel(shrink = 1f) { PcPanelLayout.animate = value; PcPanelLayout.save() }.padding(horizontal = 18.dp, vertical = 5.dp))
            }
        }
        Row(Modifier.align(Alignment.CenterEnd), verticalAlignment = Alignment.CenterVertically) {
            PcGrip(Panel.Timeline, Modifier.padding(end = 10.dp))
            PreRenderButton(store)
            BarLine()
            BarGlyph(CupertinoGlyph.Minus, stringResource(R.string.pc_zoom_out), "−") { TimelineZoomRequests.request(1f / 1.5f) }
            BarTool(EditIcon.Fullscreen, stringResource(R.string.pc_sc_fit), "\\") { TimelineZoomRequests.fit() }
            BarGlyph(CupertinoGlyph.Plus, stringResource(R.string.pc_zoom_in), "=") { TimelineZoomRequests.request(1.5f) }
            BarLine()
            BarGlyph(CupertinoGlyph.QuestionCircle, stringResource(R.string.pc_shortcuts), "F1") { com.aurea.pc.PcShortcuts.helpOpen = true }
        }
    }
}

@Composable
private fun BarLine() = Box(Modifier.padding(horizontal = 8.dp).width(1.dp).height(18.dp).background(AureaColors.EditorBarLine))

@Composable
private fun BarTool(icon: EditIcon, label: String, keys: String, enabled: Boolean = true, on: Boolean = false, onClick: () -> Unit) =
    BarBox(label, keys, enabled, on, onClick) { EditToolIcon(icon, if (!enabled) AureaColors.Disabled else if (on) AureaColors.Accent else AureaColors.Text, 18.dp) }

@Composable
private fun BarGlyph(glyph: Char, label: String, keys: String, onClick: () -> Unit) = BarBox(label, keys, true, false, onClick) { CupertinoIcon(glyph, 16.dp, AureaColors.Text) }

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun BarBox(label: String, keys: String, enabled: Boolean, on: Boolean, onClick: () -> Unit, content: @Composable () -> Unit) = TooltipArea({
    Text(if (keys.isEmpty()) label else "$label  ($keys)", color = AureaColors.Text, fontSize = 12.sp,
        modifier = Modifier.background(AureaColors.SurfaceHigh, RoundedCornerShape(6.dp)).padding(horizontal = 8.dp, vertical = 4.dp))
}, delayMillis = 400) {
    Box(Modifier.size(34.dp).clip(RoundedCornerShape(8.dp)).background(if (on) AureaColors.AccentDim else androidx.compose.ui.graphics.Color.Transparent)
        .semantics { contentDescription = label; selected = on }.tocavel(enabled = enabled, shrink = 1f, onClick = onClick), contentAlignment = Alignment.Center) { content() }
}

private fun Modifier.parked() = layout { m, c ->
    m.measure(androidx.compose.ui.unit.Constraints.fixed(c.maxWidth, 400))
    layout(0, 0) { }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun StudioTooltip(tag: String, label: String, content: @Composable () -> Unit) {
    val key = PcStudio.keys[tag]
    TooltipArea(
        tooltip = {
            Text(if (key == null) label else "$label  ($key)", color = AureaColors.Text, fontSize = 12.sp,
                modifier = Modifier.background(AureaColors.SurfaceHigh, RoundedCornerShape(6.dp)).padding(horizontal = 8.dp, vertical = 4.dp))
        },
        delayMillis = 450,
        content = content,
    )
}

/** O vídeo exportado: um quadro dele; clicar toca no player do Windows. */
@Composable
private fun ResultPoster(uri: android.net.Uri, modifier: Modifier) {
    val file = androidx.compose.runtime.remember(uri) { java.io.File(uri.path.orEmpty()) }
    val frame by androidx.compose.runtime.produceState<androidx.compose.ui.graphics.ImageBitmap?>(null, file) {
        value = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { runCatching { com.aurea.pc.PcMedia.thumbnail(file, 1280, 1280)?.asImageBitmap() }.getOrNull() }
    }
    val play = stringResource(R.string.pc_sc_play)
    Box(modifier.background(androidx.compose.ui.graphics.Color.Black).semantics { contentDescription = play }.tocavel(shrink = 1f) { com.aurea.pc.PcIntents.openFile(file) }, contentAlignment = Alignment.Center) {
        frame?.let { androidx.compose.foundation.Image(it, null, Modifier.fillMaxSize()) }
        Box(Modifier.size(64.dp).background(AureaColors.Accent, androidx.compose.foundation.shape.CircleShape), contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.PlayFill, 26.dp, AureaColors.OnAccent)
        }
    }
}

/** O menu do botão direito: vale para a camada clicada ou para todas as escolhidas. */
@Composable
private fun ClipMenu(store: EditorStore, id: Long, onDismiss: () -> Unit) {
    val layer = store.layers.firstOrNull { it.id == id } ?: return onDismiss()
    val ids = if (id in store.selection) store.selection.toList() else listOf(id)
    val free = !layer.locked
    AnchoredMenu(true, onDismiss, buildList {
        add(MenuEntry.Item(stringResource(R.string.edit_clip_split), shortcut = "Ctrl+K", enabled = free) { store.splitAtPlayhead(ids) })
        add(MenuEntry.Item(stringResource(R.string.edit_clip_duplicate), shortcut = "Ctrl+D") { store.duplicateLayers(ids) })
        add(MenuEntry.Item(stringResource(R.string.common_copy), shortcut = "Ctrl+C") { store.copyLayers(ids) })
        add(MenuEntry.Item(stringResource(R.string.common_paste), shortcut = "Ctrl+V") { store.pasteLayers() })
        add(MenuEntry.Divider)
        if (layer.kind == LayerType.Video.kind && layer.hasSound && ids.size == 1) add(MenuEntry.Item(stringResource(R.string.pc_unlink_audio), enabled = free) { store.extractAudio(id) })
        if (layer.kind == LayerType.Group.kind && ids.size == 1) {
            add(MenuEntry.Item(stringResource(R.string.studio_enter_group)) { store.openPrecomp(id) })
            add(MenuEntry.Item(stringResource(R.string.studio_ungroup), shortcut = "Ctrl+Shift+G", enabled = free) { store.ungroupPrecomp(id) })
        }
        if (layer.kind != LayerType.Audio.kind) add(MenuEntry.Item(stringResource(R.string.studio_group), shortcut = "Ctrl+G") { store.precompose(ids) })
        add(MenuEntry.Item(stringResource(if (layer.visible) R.string.editor_ocultar_camada else R.string.editor_mostrar_camada)) { ids.forEach { store.setLayerVisible(it, !layer.visible) } })
        add(MenuEntry.Item(stringResource(if (layer.locked) R.string.editor_desbloquear_camada else R.string.editor_bloquear_camada)) { ids.forEach { store.setLayerLocked(it, !layer.locked) } })
        add(MenuEntry.Divider)
        add(MenuEntry.Item(stringResource(R.string.edit_clip_delete), shortcut = "Delete", enabled = free, destructive = true) { store.deleteLayers(ids) })
    }, width = 240.dp, tone = AureaSurfaceTone.Editor, tag = "studio.clipMenu")
}
