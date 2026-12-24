package com.aurea.pc

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.sizeIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asComposeImageBitmap
import androidx.compose.ui.graphics.toAwtImage
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.awt.awtEventOrNull
import androidx.compose.ui.input.key.type
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.editor.EditorUi
import com.aurea.aurea.editor.ShellSheet
import com.aurea.aurea.editor.StageView
import com.aurea.aurea.editor.ViewModes
import com.aurea.aurea.editor.openAdd
import com.aurea.aurea.editor.openPanel
import com.aurea.aurea.editor.openSheet
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.panels.PanelRequests
import com.aurea.aurea.editor.panels.TransformTab
import com.aurea.aurea.editor.timeline.TimelineZoomRequests
import com.aurea.aurea.engine.TrackProperty
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.state.GIZMO_ROTATE
import com.aurea.aurea.state.Screen
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.LayerType
import java.awt.event.KeyEvent as Awt

/**
 * O teclado do After Effects inteiro no Aurea PC com a interface do iPad ([PcVariant.ipad]).
 *
 * A tabela segue a lista de atalhos padrão do AE (Windows, 2026; a cópia de referência
 * está em build/reference/ae2026/workspace/atalhos_padrao.txt): cada comando do AE com a
 * mesma tecla faz a ação equivalente do Aurea — pelas funções do EditorStore e pelos
 * painéis e folhas da própria interface do iPad. O que o Aurea não tem aparece na folha
 * (F1) em "Sem equivalente no Aurea", para ninguém achar que a tecla quebrou.
 *
 * As teclas são lidas pelo código estendido do AWT (o caractere da tecla no layout do
 * Windows): no ABNT2, [ ] ; ' / \ caem nos comandos certos, e o Ç faz o papel do ` do AE.
 */
object PcAeKeymap {
    /** A casca do editor aberta (PanelRouting.onEditorUi). */
    @Volatile internal var ui: EditorUi? = null

    private val pt = java.util.Locale.getDefault().language == "pt"
    private val keyLog = System.getenv("AUREA_KEYLOG") == "1"

    private enum class G(val pt: String, val en: String) {
        Playback("Tempo e reprodução", "Time and playback"),
        WorkArea("Área de trabalho e marcas", "Work area and markers"),
        Timeline("Timeline", "Timeline"),
        Reveal("Mostrar propriedades", "Reveal properties"),
        Keys("Keyframes", "Keyframes"),
        Layers("Camadas", "Layers"),
        Nudge("Ajuste fino", "Nudge"),
        Create("Criar", "New"),
        Edit("Editar", "Edit"),
        View("Visualizar", "View"),
        Tools("Ferramentas", "Tools"),
        Panels("Painéis e janelas", "Panels and windows"),
        Project("Projeto e arquivo", "Project and file"),
        Text("Texto (editando)", "Text (while editing)"),
    }

    private class Chord(val codes: IntArray, val ctrl: Boolean, val shift: Boolean, val alt: Boolean, val pad: Int)

    /** [text]: vale só escrevendo um texto (e só ele vale aí). */
    private class Cmd(val group: G, val pt: String, val en: String, val spec: String, val text: Boolean, val run: (EditorStore) -> Unit) {
        /** A lista de atalhos e os Ajustes: valem em qualquer tela. */
        val global: Boolean get() = spec == "F1 | Ctrl+Alt+'" || spec == "Ctrl+Alt+; | Ctrl+,"
        val chords: List<Chord> = spec.split(" | ").map(::parse)
        val keys: String = spec.split(" | ").joinToString("  ·  ", transform = ::pretty)
    }

    // ---- Teclas -----------------------------------------------------------------------------

    private const val ANY = 0
    private const val MAIN = 1
    private const val PAD = 2
    private const val CEDILLA = 0x010000E7

    private fun parse(spec: String): Chord {
        val parts = spec.split('+')
        val key = parts.last()
        val mods = parts.dropLast(1).toSet()
        val (codes, pad) = when {
            key.length == 1 && key[0] in 'A'..'Z' -> intArrayOf(Awt.VK_A + (key[0] - 'A')) to ANY
            key.length == 1 && key[0] in '0'..'9' -> intArrayOf(Awt.VK_0 + (key[0] - '0')) to MAIN
            key.length > 1 && key[0] == 'F' && key.drop(1).all { it.isDigit() } -> intArrayOf(Awt.VK_F1 + key.drop(1).toInt() - 1) to ANY
            key.startsWith("Num") && key.length == 4 && key[3].isDigit() ->
                (if (key[3] == '0') intArrayOf(Awt.VK_NUMPAD0, Awt.VK_INSERT) else intArrayOf(Awt.VK_NUMPAD0 + (key[3] - '0'))) to PAD
            else -> when (key) {
                "NumPlus" -> intArrayOf(Awt.VK_ADD) to PAD
                "NumMinus" -> intArrayOf(Awt.VK_SUBTRACT) to PAD
                "NumStar" -> intArrayOf(Awt.VK_MULTIPLY) to PAD
                "NumSlash" -> intArrayOf(Awt.VK_DIVIDE) to PAD
                "NumDot" -> intArrayOf(Awt.VK_DECIMAL, Awt.VK_SEPARATOR, Awt.VK_DELETE) to PAD
                "NumEnter" -> intArrayOf(Awt.VK_ENTER) to PAD
                "Enter" -> intArrayOf(Awt.VK_ENTER) to MAIN
                "Left" -> intArrayOf(Awt.VK_LEFT) to ANY
                "Right" -> intArrayOf(Awt.VK_RIGHT) to ANY
                "Up" -> intArrayOf(Awt.VK_UP) to ANY
                "Down" -> intArrayOf(Awt.VK_DOWN) to ANY
                "PgUp" -> intArrayOf(Awt.VK_PAGE_UP) to ANY
                "PgDn" -> intArrayOf(Awt.VK_PAGE_DOWN) to ANY
                "Home" -> intArrayOf(Awt.VK_HOME) to ANY
                "End" -> intArrayOf(Awt.VK_END) to ANY
                "Space" -> intArrayOf(Awt.VK_SPACE) to ANY
                "Esc" -> intArrayOf(Awt.VK_ESCAPE) to ANY
                "Delete" -> intArrayOf(Awt.VK_DELETE) to MAIN
                "Backspace" -> intArrayOf(Awt.VK_BACK_SPACE) to ANY
                "Tab" -> intArrayOf(Awt.VK_TAB) to ANY
                "[" -> intArrayOf(Awt.VK_OPEN_BRACKET) to ANY
                "]" -> intArrayOf(Awt.VK_CLOSE_BRACKET) to ANY
                ";" -> intArrayOf(Awt.VK_SEMICOLON) to ANY
                "'" -> intArrayOf(Awt.VK_QUOTE) to ANY
                "," -> intArrayOf(Awt.VK_COMMA) to ANY
                "." -> intArrayOf(Awt.VK_PERIOD) to ANY
                "/" -> intArrayOf(Awt.VK_SLASH) to ANY
                "\\" -> intArrayOf(Awt.VK_BACK_SLASH) to ANY
                "`" -> intArrayOf(Awt.VK_BACK_QUOTE, CEDILLA) to ANY
                "=" -> intArrayOf(Awt.VK_EQUALS) to MAIN
                "-" -> intArrayOf(Awt.VK_MINUS) to MAIN
                else -> error("tecla desconhecida no mapa do AE: $key")
            }
        }
        return Chord(codes, "Ctrl" in mods, "Shift" in mods, "Alt" in mods, pad)
    }

    private fun pretty(spec: String) = spec
        .replace("NumPlus", "Num +").replace("NumMinus", "Num −").replace("NumStar", "Num *").replace("NumSlash", "Num /")
        .replace("NumDot", "Num .").replace("NumEnter", "Num Enter").replace(Regex("Num(\\d)"), "Num $1")
        .replace("Left", "←").replace("Right", "→").replace("Up", "↑").replace("Down", "↓").replace("`", "` (Ç)")
        .replace("+", " + ")

    private fun matches(c: Chord, code: Int, ext: Int, location: Int, ctrl: Boolean, shift: Boolean, alt: Boolean): Boolean {
        if (c.ctrl != ctrl || c.shift != shift || c.alt != alt) return false
        val onPad = location == Awt.KEY_LOCATION_NUMPAD
        if (c.pad == PAD && !onPad) return false
        if (c.pad == MAIN && onPad) return false
        // Num0 e Num . sem o NumLock chegam como Insert e Delete do teclado numérico.
        return c.codes.any { it == ext || it == code }
    }

    // ---- Ajudantes ----------------------------------------------------------------------------

    private fun layer(store: EditorStore) = store.layers.firstOrNull { it.id == store.primary }
    private fun selected(store: EditorStore) = store.layers.filter { it.id in store.selection }

    private fun panel(store: EditorStore, p: EditorPanel, toggle: Boolean = true) {
        val ui = ui ?: return
        if (store.primary == null && p != EditorPanel.Captions) return
        if (toggle && ui.panel == p) ui.panel = null else openPanel(store, ui, p)
    }

    private fun transform(store: EditorStore, tab: TransformTab) {
        val ui = ui ?: return
        val l = layer(store) ?: return
        if (l.kind == LayerType.Audio.kind) return
        PanelRequests.transformTab = tab
        // Arranjo largo (Studio): o painel de Transformar lê o pedido de aba daqui.
        com.aurea.aurea.editor.StudioRequests.transformTab = tab
        if (ui.panel != EditorPanel.Transform) openPanel(store, ui, EditorPanel.Transform)
    }

    private fun sheet(store: EditorStore, s: ShellSheet) { ui?.let { openSheet(store, it, s) } }

    private fun threeD(store: EditorStore) = layer(store)?.isThreeD == true

    private fun key(store: EditorStore, props: IntArray) { if (store.primary != null) store.toggleTransformKeyframe(props) }

    private fun nudgePosition(store: EditorStore, dx: Float, dy: Float) {
        val d = store.detail ?: return
        if (layer(store)?.locked == true) return
        store.setTransform2(TrackProperty.POSITION_X, d.position[0] + dx, TrackProperty.POSITION_Y, d.position[1] + dy)
    }

    private fun nudgeRotation(store: EditorStore, by: Float) {
        val d = store.detail ?: return
        store.setTransform(TrackProperty.ROTATION_Z, d.rotation[2] + by)
    }

    private fun nudgeScale(store: EditorStore, percent: Float) {
        val d = store.detail ?: return
        fun step(v: Float) = v + percent / 100f * (if (v < 0f) -1f else 1f)
        store.setTransform2(TrackProperty.SCALE_X, step(d.scale[0]), TrackProperty.SCALE_Y, step(d.scale[1]))
    }

    private fun nudgeOpacity(store: EditorStore, percent: Float) {
        val d = store.detail ?: return
        store.setTransform(TrackProperty.OPACITY, (d.opacity + percent / 100f).coerceIn(0f, 1f))
    }

    private fun moveTime(store: EditorStore, frames: Int) {
        if (store.playing) store.pause()
        val ids = selected(store).filter { !it.locked }.map { it.id }
        if (ids.isNotEmpty()) store.moveLayers(ids, frames)
    }

    private fun selectIndex(store: EditorStore, index: Int, additive: Boolean) {
        val row = store.layers.getOrNull(index) ?: return
        if (additive && row.id in store.selection) store.select(row.id, additive = true, openOptions = false)
        else store.select(row.id, additive = additive, openOptions = false)
    }

    private fun neighborAdd(store: EditorStore, delta: Int) {
        val ids = store.selection
        val edge = if (delta < 0) store.layers.indexOfFirst { it.id in ids } else store.layers.indexOfLast { it.id in ids }
        store.layers.getOrNull(edge + delta)?.let { store.select(it.id, additive = true, openOptions = false) }
    }

    private fun reorderEdge(store: EditorStore, top: Boolean) {
        if (store.selection.isEmpty()) return
        com.aurea.aurea.editor.aeReorder(store, store.selection.toSet(), if (top) 0 else store.layers.size - store.selection.size)
    }

    private fun blendStep(store: EditorStore, by: Int) {
        val d = store.detail ?: return
        store.setBlendMode(((d.blendMode + by) % 39 + 39) % 39)
    }

    private fun quality(store: EditorStore, q: Int? = null, sampling: Int? = null) {
        selected(store).forEach { store.setLayerQuality(it.id, q ?: it.quality, sampling ?: if (it.bicubic) 1 else 0) }
    }

    private fun goToMarker(store: EditorStore, n: Int) {
        val frames = store.markers.frames.sorted()
        frames.getOrNull(if (n == 0) 9 else n - 1)?.let { store.seek(it) }
    }

    private fun workAreaToSelection(store: EditorStore) {
        val sel = selected(store)
        if (sel.isEmpty()) return
        store.setWorkArea(sel.minOf { it.startFrame }, sel.maxOf { it.endFrame })
    }

    private fun alignToComp(store: EditorStore, end: Boolean) {
        val last = store.project.durationFrames
        selected(store).filter { !it.locked }.forEach { l ->
            val delta = if (end) last - l.endFrame else -l.startFrame
            if (delta != 0) store.moveLayers(listOf(l.id), delta)
        }
    }

    private fun stretchToPlayhead(store: EditorStore, inPoint: Boolean) {
        val l = layer(store) ?: return
        val t = store.playhead
        if (inPoint) { if (t < l.endFrame) store.stretchLayerSpan(l.id, t, l.endFrame) }
        else if (t + 1 > l.startFrame) store.stretchLayerSpan(l.id, l.startFrame, t + 1)
    }

    private fun maskIndex(store: EditorStore): Int? = store.maskEdit ?: if ((store.detail?.maskCount ?: 0) > 0) 0 else null

    private fun removeAllEffects(store: EditorStore) {
        if (store.primary == null) return
        store.beginGesture("remover efeitos")
        store.effects.toList().asReversed().forEach { store.removeEffect(it.effectId) }
        store.endGesture()
    }

    private fun stageZoom(store: EditorStore, factor: Float) {
        StageView.set(store, StageView.zoom * factor, StageView.panX, StageView.panY)
    }

    private fun textSize(store: EditorStore, by: Float) {
        val size = store.textDetail?.size ?: return
        store.setTextSize(size + by)
    }

    private fun textStyle(store: EditorStore, index: Int, by: Float?, reset: Float = 0f) {
        val v = store.textStyle ?: return
        if (index !in v.indices) return
        store.setTextStyleValue(index, if (by == null) reset else v[index] + by)
    }

    private fun toast(ptText: String, enText: String) = PcToasts.show(if (pt) ptText else enText, false)

    // ---- Instantâneos (F5–F8) e quadro --------------------------------------------------------

    private val snapshots = arrayOfNulls<ImageBitmap>(4)
    private var shown by mutableStateOf<Pair<Int, ImageBitmap>?>(null)

    private fun frame(store: EditorStore): org.jetbrains.skia.Bitmap? = store.captureBitmap(2048, preview = true)?.sk

    private fun takeSnapshot(store: EditorStore, n: Int) {
        val bmp = frame(store) ?: return
        snapshots[n] = bmp.asComposeImageBitmap()
        toast("Instantâneo ${n + 1} guardado", "Snapshot ${n + 1} taken")
    }

    private fun copyFrame(store: EditorStore) {
        val bmp = frame(store) ?: return
        val image = bmp.asComposeImageBitmap().toAwtImage()
        val t = object : java.awt.datatransfer.Transferable {
            override fun getTransferDataFlavors() = arrayOf(java.awt.datatransfer.DataFlavor.imageFlavor)
            override fun isDataFlavorSupported(f: java.awt.datatransfer.DataFlavor) = f == java.awt.datatransfer.DataFlavor.imageFlavor
            override fun getTransferData(f: java.awt.datatransfer.DataFlavor): Any = image
        }
        // Outro programa com a área de transferência aberta: o Windows recusa (IllegalStateException).
        runCatching { java.awt.Toolkit.getDefaultToolkit().systemClipboard.setContents(t, null) }
            .onSuccess { toast("Quadro copiado", "Frame copied") }
            .onFailure { toast("Não deu para copiar o quadro", "Could not copy the frame") }
    }

    private fun saveFrame(store: EditorStore) {
        val bmp = frame(store) ?: return
        val png = org.jetbrains.skia.Image.makeFromBitmap(bmp).encodeToData(org.jetbrains.skia.EncodedImageFormat.PNG)?.bytes ?: return
        val name = store.project.title.ifBlank { "Aurea" } + "_" + store.playhead + ".png"
        PcFileDialogs.save(name, "image/png") { uri ->
            val path = uri?.path ?: return@save
            runCatching { java.io.File(path).writeBytes(png) }
                .onSuccess { toast("Quadro salvo", "Frame saved") }
                .onFailure { toast("Não deu para salvar o quadro", "Could not save the frame") }
        }
    }

    private fun replaceFootage(store: EditorStore) {
        val id = store.primary ?: return
        PcFileDialogs.open(null, multiple = false) { uris -> uris.firstOrNull()?.let { store.replaceMedia(id, it) } }
    }

    private fun editOriginal(store: EditorStore) {
        val id = store.primary ?: return
        val path = store.layerSourcePath(id)?.let { java.io.File(it) }?.takeIf { it.isFile } ?: return
        runCatching { java.awt.Desktop.getDesktop().open(path) }
    }

    /** O instantâneo na frente da prévia enquanto F5–F8 estão apertadas. */
    @Composable
    fun Snapshot() {
        val (n, image) = shown ?: return
        Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.35f)), contentAlignment = Alignment.Center) {
            Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Image(image, null, Modifier.sizeIn(maxWidth = 900.dp, maxHeight = 620.dp).border(1.dp, AureaColors.Hairline))
                Text((if (pt) "Instantâneo " else "Snapshot ") + (n + 1), color = Color.White, fontSize = 13.sp)
            }
        }
    }

    // ---- A tabela -----------------------------------------------------------------------------

    private val cmds = mutableListOf<Cmd>()
    private fun c(g: G, pt: String, en: String, spec: String, run: (EditorStore) -> Unit) { cmds += Cmd(g, pt, en, spec, false, run) }
    private fun t(pt: String, en: String, spec: String, run: (EditorStore) -> Unit) { cmds += Cmd(G.Text, pt, en, spec, true, run) }

    init {
        // --- Tempo e reprodução (CCompTime, CEggApp) ---
        c(G.Playback, "Tocar / pausar", "Play / pause", "Space | Shift+Space | Num0 | Shift+Num0 | NumDot") { it.togglePlayback() }
        c(G.Playback, "Pré-renderizar a prévia", "Pre-render the preview", "Ctrl+Num0 | Alt+Num0 | Ctrl+Shift+Num0") {
            if (it.preRenderPreparing || it.preRenderProgress.running) it.cancelPreRender() else it.startPreRender(1)
        }
        c(G.Playback, "Ir para o início", "Go to start", "Home | Ctrl+Alt+Left") { it.seek(0) }
        c(G.Playback, "Ir para o fim", "Go to end", "End | Ctrl+Alt+Right") { it.seek((it.project.durationFrames - 1).coerceAtLeast(0)) }
        c(G.Playback, "Quadro anterior", "Previous frame", "PgUp | Ctrl+Left") { it.step(-1) }
        c(G.Playback, "Próximo quadro", "Next frame", "PgDn | Ctrl+Right") { it.step(1) }
        c(G.Playback, "10 quadros para trás", "Back 10 frames", "Shift+PgUp | Ctrl+Shift+Left") { it.step(-10) }
        c(G.Playback, "10 quadros para a frente", "Forward 10 frames", "Shift+PgDn | Ctrl+Shift+Right") { it.step(10) }
        c(G.Playback, "Ir ao início da camada", "Go to layer in point", "I") { s -> layer(s)?.let { s.seek(it.startFrame) } }
        c(G.Playback, "Ir ao fim da camada", "Go to layer out point", "O") { s -> layer(s)?.let { s.seek((it.endFrame - 1).coerceAtLeast(it.startFrame)) } }
        c(G.Playback, "Ponto de edição anterior", "Previous in/out point", "Ctrl+Alt+Shift+Left") { it.stepTransportEdges(-1) }
        c(G.Playback, "Próximo ponto de edição", "Next in/out point", "Ctrl+Alt+Shift+Right") { it.stepTransportEdges(1) }
        c(G.Playback, "Keyframe anterior", "Previous keyframe", "J | Shift+J") { it.stepToKeyframe(-1) }
        c(G.Playback, "Próximo keyframe", "Next keyframe", "K | Shift+K") { it.stepToKeyframe(1) }
        c(G.Playback, "Ir para o tempo…", "Go to time…", "Alt+Shift+J") { sheet(it, ShellSheet.GoToTime) }

        // --- Área de trabalho e marcas ---
        c(G.WorkArea, "Início da área de trabalho no cursor", "Work area start at playhead", "B") { it.setWorkAreaStartAtPlayhead() }
        c(G.WorkArea, "Fim da área de trabalho no cursor", "Work area end at playhead", "N") { it.setWorkAreaEndAtPlayhead() }
        c(G.WorkArea, "Área de trabalho nas camadas escolhidas", "Work area to selected layers", "Ctrl+Alt+B") { workAreaToSelection(it) }
        c(G.WorkArea, "Ir ao início da área de trabalho", "Go to work area start", "Shift+Home") { s -> s.seek(s.workArea?.first ?: 0) }
        c(G.WorkArea, "Ir ao fim da área de trabalho", "Go to work area end", "Shift+End") { s ->
            s.seek(((s.workArea?.second ?: s.project.durationFrames) - 1).coerceAtLeast(0))
        }
        c(G.WorkArea, "Cortar a composição na área de trabalho", "Trim comp to work area", "Ctrl+Shift+X") { it.trimToWorkArea() }
        c(G.WorkArea, "Marca no cursor", "Add marker", "NumStar") { it.toggleMarker() }
        c(G.WorkArea, "Marca com nome e cor…", "Add marker with dialog…", "Alt+NumStar") { it.editMarkerAtPlayhead() }
        for (n in 0..9) {
            c(G.WorkArea, "Ir para a marca $n", "Go to marker $n", "$n") { goToMarker(it, n) }
            c(G.WorkArea, "Marca no cursor ($n)", "Set marker $n", "Shift+$n") { s -> if (s.playhead !in s.markers.frames) s.toggleMarker() }
        }

        // --- Timeline ---
        c(G.Timeline, "Aproximar o tempo", "Zoom in (time)", "=") { TimelineZoomRequests.request(1.5f) }
        c(G.Timeline, "Afastar o tempo", "Zoom out (time)", "-") { TimelineZoomRequests.request(1f / 1.5f) }
        c(G.Timeline, "Zoom em quadros", "Zoom to frames", ";") { TimelineZoomRequests.request(40f) }
        c(G.Timeline, "Composição inteira na timeline", "Whole comp in the timeline", "Shift+; | Alt+;") { TimelineZoomRequests.request(0.01f) }
        c(G.Timeline, "Abrir as trilhas da camada", "Twirl the layer open", "Ctrl+` | Ctrl+Shift+` | Shift+`") { s -> s.primary?.let { s.toggleTimelineTracks(it) } }
        c(G.Timeline, "Editor de gráficos (curva)", "Graph editor", "Shift+F3") { panel(it, EditorPanel.Curve) }
        c(G.Timeline, "Mesclagem (colunas de modos)", "Modes (blending)", "F4") { panel(it, EditorPanel.Appearance) }
        c(G.Timeline, "Opções da camada (pai, chaves)", "Layer switches and parent", "Shift+F4 | Ctrl+Shift+Y") { panel(it, EditorPanel.LayerOptions) }

        // --- Mostrar propriedades (abre o painel do iPad na aba certa) ---
        c(G.Reveal, "Posição", "Position", "P | Shift+P | Ctrl+Shift+P") { transform(it, TransformTab.Mover) }
        c(G.Reveal, "Escala", "Scale", "S | Shift+S") { transform(it, TransformTab.Escalar) }
        c(G.Reveal, "Rotação", "Rotation", "R | Shift+R | Ctrl+Shift+R | Ctrl+Alt+Shift+R") { transform(it, TransformTab.Girar) }
        c(G.Reveal, "Ponto de ancoragem", "Anchor point", "A | Shift+A") { transform(it, TransformTab.Pivo) }
        c(G.Reveal, "Opacidade", "Opacity", "T | Shift+T | Ctrl+Shift+O") { s -> if (layer(s)?.kind != LayerType.Audio.kind) panel(s, EditorPanel.Appearance) }
        c(G.Reveal, "Áudio", "Audio levels", "L | Shift+L") { panel(it, EditorPanel.Audio) }
        c(G.Reveal, "Efeitos", "Effects", "E | Shift+E") { panel(it, EditorPanel.Effects) }
        c(G.Reveal, "Máscaras (forma e difusão)", "Masks (path and feather)", "M | Shift+M | F | Shift+F | Ctrl+Shift+M | Ctrl+Shift+F") { panel(it, EditorPanel.Mask) }
        c(G.Reveal, "Propriedades animadas", "Animated properties", "U | Shift+U") { s ->
            s.selection.forEach { id -> if (id !in s.timelineExpandedLayers) s.toggleTimelineTracks(id) }
        }

        // --- Keyframes ---
        c(G.Keys, "Keyframe de posição", "Position keyframe", "Alt+Shift+P") { s ->
            key(s, if (threeD(s)) intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y, TrackProperty.POSITION_Z) else intArrayOf(TrackProperty.POSITION_X, TrackProperty.POSITION_Y))
        }
        c(G.Keys, "Keyframe de escala", "Scale keyframe", "Alt+Shift+S") { s ->
            key(s, if (threeD(s)) intArrayOf(TrackProperty.SCALE_X, TrackProperty.SCALE_Y, TrackProperty.SCALE_Z) else intArrayOf(TrackProperty.SCALE_X, TrackProperty.SCALE_Y))
        }
        c(G.Keys, "Keyframe de rotação", "Rotation keyframe", "Alt+Shift+R") { s ->
            key(s, if (threeD(s)) intArrayOf(TrackProperty.ROTATION_X, TrackProperty.ROTATION_Y, TrackProperty.ROTATION_Z) else intArrayOf(TrackProperty.ROTATION_Z))
        }
        c(G.Keys, "Keyframe de ancoragem", "Anchor keyframe", "Alt+Shift+A") { s ->
            key(s, if (threeD(s)) intArrayOf(TrackProperty.ANCHOR_X, TrackProperty.ANCHOR_Y, TrackProperty.ANCHOR_Z) else intArrayOf(TrackProperty.ANCHOR_X, TrackProperty.ANCHOR_Y))
        }
        c(G.Keys, "Keyframe de opacidade", "Opacity keyframe", "Alt+Shift+T") { key(it, intArrayOf(TrackProperty.OPACITY)) }
        c(G.Keys, "Keyframe de volume", "Audio level keyframe", "Alt+Shift+L") { if (it.primary != null) it.toggleVolumeKeyframe() }
        c(G.Keys, "Keyframe da forma da máscara", "Mask path keyframe", "Alt+Shift+M") { s ->
            maskIndex(s)?.let { m -> s.toggleMaskPointsKey(m, emptyList()) }
        }
        c(G.Keys, "Keyframe da difusão da máscara", "Mask feather keyframe", "Alt+Shift+F") { s -> maskIndex(s)?.let { m -> s.toggleMaskParamKey(m, 0) } }
        c(G.Keys, "Easy Ease", "Easy Ease", "F9") { it.easeTimelineKeys(0) }
        c(G.Keys, "Easy Ease de entrada", "Easy Ease In", "Shift+F9") { it.easeTimelineKeys(1) }
        c(G.Keys, "Easy Ease de saída", "Easy Ease Out", "Ctrl+Shift+F9") { it.easeTimelineKeys(2) }
        c(G.Keys, "Interpolação e velocidade (curva, Hold)", "Interpolation, velocity, hold", "Ctrl+Alt+K | Ctrl+Shift+K | Ctrl+Alt+H") { panel(it, EditorPanel.Curve, toggle = false) }
        c(G.Keys, "Escolher todos os keyframes", "Select all keyframes", "Ctrl+Alt+A") { it.selectAllTimelineKeys() }
        c(G.Keys, "Tirar a escolha dos keyframes", "Deselect keyframes", "Shift+F2 | Ctrl+Alt+Shift+A") { it.clearKeySelection() }
        c(G.Keys, "Keyframes 1 quadro antes", "Nudge keyframes earlier", "Alt+Left") { it.shiftTimelineKeys(-1) }
        c(G.Keys, "Keyframes 1 quadro depois", "Nudge keyframes later", "Alt+Right") { it.shiftTimelineKeys(1) }
        c(G.Keys, "Keyframes 10 quadros antes", "Nudge keyframes 10 earlier", "Alt+Shift+Left") { it.shiftTimelineKeys(-10) }
        c(G.Keys, "Keyframes 10 quadros depois", "Nudge keyframes 10 later", "Alt+Shift+Right") { it.shiftTimelineKeys(10) }
        c(G.Keys, "Colar keyframes invertidos", "Paste keyframes reversed", "Ctrl+Shift+V") { s -> s.pasteTimelineKeys(); s.timeReverseTimelineKeys() }

        // --- Camadas ---
        c(G.Layers, "Início da camada no cursor", "Move in point to playhead", "[ | Shift+[") { s -> layer(s)?.let { s.moveLayerToPlayhead(it.id, alignEnd = false) } }
        c(G.Layers, "Fim da camada no cursor", "Move out point to playhead", "] | Shift+]") { s -> layer(s)?.let { s.moveLayerToPlayhead(it.id, alignEnd = true) } }
        c(G.Layers, "Aparar o início no cursor", "Trim in point", "Alt+[ | Alt+Shift+[") { s -> layer(s)?.let { s.trimToPlayhead(it.id, start = true, live = false) } }
        c(G.Layers, "Aparar o fim no cursor", "Trim out point", "Alt+] | Alt+Shift+]") { s -> layer(s)?.let { s.trimToPlayhead(it.id, start = false, live = false) } }
        c(G.Layers, "Esticar o início até o cursor", "Stretch in point to playhead", "Ctrl+Shift+,") { stretchToPlayhead(it, inPoint = true) }
        c(G.Layers, "Esticar o fim até o cursor", "Stretch out point to playhead", "Ctrl+Alt+,") { stretchToPlayhead(it, inPoint = false) }
        c(G.Layers, "Camada no começo da composição", "Align layer to comp start", "Alt+Home") { alignToComp(it, end = false) }
        c(G.Layers, "Camada no fim da composição", "Align layer to comp end", "Alt+End") { alignToComp(it, end = true) }
        c(G.Layers, "Dividir camada", "Split layer", "Ctrl+Shift+D") { it.splitAtPlayhead() }
        c(G.Layers, "Inverter a camada no tempo", "Time-reverse layer", "Ctrl+Alt+R") { s -> s.detail?.let { s.setLayerReversed(!it.reversed) } }
        c(G.Layers, "Remapear o tempo", "Enable time remapping", "Ctrl+Alt+T") { if (it.primary != null) it.enableManualTimeRemap() }
        c(G.Layers, "Orientar automaticamente", "Auto-orient", "Ctrl+Alt+O") { s -> if (s.primary != null) s.setLayerAutoOrient(if (s.layerAutoOrient() == 0) 1 else 0) }
        for (n in 1..9) {
            c(G.Layers, "Escolher a camada $n", "Select layer $n", "Num$n") { selectIndex(it, n - 1, additive = false) }
            c(G.Layers, "Somar a camada $n", "Toggle layer $n", "Shift+Num$n") { selectIndex(it, n - 1, additive = true) }
        }
        c(G.Layers, "Camada de cima", "Select previous layer", "Ctrl+Up") { it.selectNeighbor(-1) }
        c(G.Layers, "Camada de baixo", "Select next layer", "Ctrl+Down") { it.selectNeighbor(1) }
        c(G.Layers, "Somar a camada de cima", "Add previous layer", "Ctrl+Shift+Up") { neighborAdd(it, -1) }
        c(G.Layers, "Somar a camada de baixo", "Add next layer", "Ctrl+Shift+Down") { neighborAdd(it, 1) }
        c(G.Layers, "Subir uma camada", "Bring layer forward", "Ctrl+] | Ctrl+Alt+Up") { com.aurea.aurea.editor.aeShift(it, up = true) }
        c(G.Layers, "Descer uma camada", "Send layer backward", "Ctrl+[ | Ctrl+Alt+Down") { com.aurea.aurea.editor.aeShift(it, up = false) }
        c(G.Layers, "Trazer para a frente", "Bring to front", "Ctrl+Shift+] | Ctrl+Alt+Shift+Up | Ctrl+Shift+=") { reorderEdge(it, top = true) }
        c(G.Layers, "Mandar para trás", "Send to back", "Ctrl+Shift+[ | Ctrl+Alt+Shift+Down | Ctrl+Shift+-") { reorderEdge(it, top = false) }
        c(G.Layers, "Próximo modo de mesclagem", "Next blending mode", "Shift+=") { blendStep(it, 1) }
        c(G.Layers, "Modo de mesclagem anterior", "Previous blending mode", "Shift+-") { blendStep(it, -1) }
        c(G.Layers, "Qualidade: melhor", "Quality: best", "Ctrl+U") { quality(it, q = 0) }
        c(G.Layers, "Qualidade: rascunho", "Quality: draft", "Ctrl+Shift+U") { quality(it, q = 1) }
        c(G.Layers, "Qualidade: arame", "Quality: wireframe", "Ctrl+Alt+Shift+U") { quality(it, q = 2) }
        c(G.Layers, "Amostragem bilinear", "Bilinear sampling", "Alt+B") { quality(it, sampling = 0) }
        c(G.Layers, "Amostragem bicúbica", "Bicubic sampling", "Alt+Shift+B") { quality(it, sampling = 1) }
        c(G.Layers, "Travar / destravar", "Lock / unlock", "Ctrl+L") { s -> selected(s).forEach { s.setLayerLocked(it.id, !it.locked) } }
        c(G.Layers, "Destravar todas", "Unlock all layers", "Ctrl+Shift+L") { s -> s.layers.filter { it.locked }.forEach { s.setLayerLocked(it.id, false) } }
        c(G.Layers, "Mostrar / esconder (vídeo)", "Toggle video", "Ctrl+Alt+Shift+V") { s -> selected(s).forEach { s.setLayerVisible(it.id, !it.visible) } }
        c(G.Layers, "Renomear", "Rename", "Enter") { sheet(it, ShellSheet.RenameLayer) }
        c(G.Layers, "Abrir o grupo (pré-composição)", "Open precomp", "NumEnter | Alt+Enter") { s -> layer(s)?.takeIf { it.kind == LayerType.Group.kind }?.let { s.openPrecomp(it.id) } }
        c(G.Layers, "Pré-compor", "Pre-compose", "Ctrl+Shift+C") { if (it.selection.isNotEmpty()) it.precompose() }
        c(G.Layers, "Agrupar", "Group", "Ctrl+G") { if (it.selection.isNotEmpty()) it.toggleGroup() }
        c(G.Layers, "Desagrupar", "Ungroup", "Ctrl+Shift+G") { s -> layer(s)?.takeIf { it.kind == LayerType.Group.kind }?.let { s.ungroupPrecomp(it.id) } }
        c(G.Layers, "Remover todos os efeitos", "Remove all effects", "Ctrl+Shift+E") { removeAllEffects(it) }
        c(G.Layers, "Apagar máscara", "Delete mask", "Alt+Delete | Alt+Backspace") { s -> maskIndex(s)?.let { s.deleteMask(it) } }
        c(G.Layers, "Inverter máscara", "Invert mask", "Ctrl+Shift+I") { s -> maskIndex(s)?.let { m -> s.setMaskFlags(m, 2, 2) } }
        c(G.Layers, "Centralizar a camada", "Center layer in view", "Ctrl+Home") { it.resetLayerPosition() }

        // --- Ajuste fino ---
        c(G.Nudge, "Mover 1 px para a esquerda", "Nudge left", "Left") { s -> if (s.primary != null) nudgePosition(s, -1f, 0f) else s.step(-1) }
        c(G.Nudge, "Mover 1 px para a direita", "Nudge right", "Right") { s -> if (s.primary != null) nudgePosition(s, 1f, 0f) else s.step(1) }
        c(G.Nudge, "Mover 1 px para cima", "Nudge up", "Up") { nudgePosition(it, 0f, -1f) }
        c(G.Nudge, "Mover 1 px para baixo", "Nudge down", "Down") { nudgePosition(it, 0f, 1f) }
        c(G.Nudge, "Mover 10 px para a esquerda", "Nudge left 10", "Shift+Left") { s -> if (s.primary != null) nudgePosition(s, -10f, 0f) else s.step(-10) }
        c(G.Nudge, "Mover 10 px para a direita", "Nudge right 10", "Shift+Right") { s -> if (s.primary != null) nudgePosition(s, 10f, 0f) else s.step(10) }
        c(G.Nudge, "Mover 10 px para cima", "Nudge up 10", "Shift+Up") { nudgePosition(it, 0f, -10f) }
        c(G.Nudge, "Mover 10 px para baixo", "Nudge down 10", "Shift+Down") { nudgePosition(it, 0f, 10f) }
        c(G.Nudge, "Girar +1°", "Rotate +1°", "NumPlus") { nudgeRotation(it, 1f) }
        c(G.Nudge, "Girar −1°", "Rotate −1°", "NumMinus") { nudgeRotation(it, -1f) }
        c(G.Nudge, "Girar +10°", "Rotate +10°", "Shift+NumPlus") { nudgeRotation(it, 10f) }
        c(G.Nudge, "Girar −10°", "Rotate −10°", "Shift+NumMinus") { nudgeRotation(it, -10f) }
        c(G.Nudge, "Escala +1 %", "Scale +1%", "Alt+NumPlus | Ctrl+NumPlus") { nudgeScale(it, 1f) }
        c(G.Nudge, "Escala −1 %", "Scale −1%", "Alt+NumMinus | Ctrl+NumMinus") { nudgeScale(it, -1f) }
        c(G.Nudge, "Escala +10 %", "Scale +10%", "Alt+Shift+NumPlus | Ctrl+Shift+NumPlus") { nudgeScale(it, 10f) }
        c(G.Nudge, "Escala −10 %", "Scale −10%", "Alt+Shift+NumMinus | Ctrl+Shift+NumMinus") { nudgeScale(it, -10f) }
        c(G.Nudge, "Opacidade +1 %", "Opacity +1%", "Ctrl+Alt+NumPlus") { nudgeOpacity(it, 1f) }
        c(G.Nudge, "Opacidade −1 %", "Opacity −1%", "Ctrl+Alt+NumMinus") { nudgeOpacity(it, -1f) }
        c(G.Nudge, "Opacidade +10 %", "Opacity +10%", "Ctrl+Alt+Shift+NumPlus") { nudgeOpacity(it, 10f) }
        c(G.Nudge, "Opacidade −10 %", "Opacity −10%", "Ctrl+Alt+Shift+NumMinus") { nudgeOpacity(it, -10f) }
        c(G.Nudge, "Camada 1 quadro antes", "Move layer 1 frame earlier", "Alt+PgUp") { moveTime(it, -1) }
        c(G.Nudge, "Camada 1 quadro depois", "Move layer 1 frame later", "Alt+PgDn") { moveTime(it, 1) }
        c(G.Nudge, "Camada 10 quadros antes", "Move layer 10 frames earlier", "Alt+Shift+PgUp") { moveTime(it, -10) }
        c(G.Nudge, "Camada 10 quadros depois", "Move layer 10 frames later", "Alt+Shift+PgDn") { moveTime(it, 10) }

        // --- Criar ---
        c(G.Create, "Novo sólido (forma)", "New solid (shape)", "Ctrl+Y") { it.addShape(0) }
        c(G.Create, "Nova camada de ajuste", "New adjustment layer", "Ctrl+Alt+Y") { it.addAdjustmentLayer() }
        c(G.Create, "Novo nulo", "New null object", "Ctrl+Alt+Shift+Y") { it.addNull(false) }
        c(G.Create, "Novo texto", "New text layer", "Ctrl+Alt+Shift+T | Ctrl+T") { it.addText() }
        c(G.Create, "Nova câmera", "New camera", "Ctrl+Alt+Shift+C") { it.addCamera() }
        c(G.Create, "Nova luz", "New light", "Ctrl+Alt+Shift+L") { it.addLight(0) }
        c(G.Create, "Nova máscara", "New mask", "Ctrl+Shift+N") { if (it.primary != null) it.addMaskPreset(0) }
        c(G.Create, "Nova composição (grupo vazio)", "New composition (empty group)", "Ctrl+N") { s ->
            s.addEmptyGroup((if (pt) "Composição " else "Comp ") + (s.layers.count { it.kind == LayerType.Group.kind } + 1))
        }

        // --- Editar ---
        c(G.Edit, "Desfazer", "Undo", "Ctrl+Z") { it.undo() }
        c(G.Edit, "Refazer", "Redo", "Ctrl+Shift+Z") { it.redo() }
        c(G.Edit, "Copiar", "Copy", "Ctrl+C | Ctrl+Alt+C") { if (!it.copyTimelineKeys()) it.copyLayers() }
        c(G.Edit, "Recortar", "Cut", "Ctrl+X") { s -> if (s.copyTimelineKeys()) s.deleteTimelineKeys() else { s.copyLayers(); s.deleteLayers() } }
        c(G.Edit, "Colar", "Paste", "Ctrl+V | Ctrl+Alt+V") { if (it.keySelectMode) it.pasteTimelineKeys() else it.pasteLayers() }
        c(G.Edit, "Duplicar", "Duplicate", "Ctrl+D") { if (!it.duplicateTimelineKeys()) it.duplicateLayers() }
        c(G.Edit, "Apagar", "Clear", "Delete | Backspace | Ctrl+Delete") { if (!it.deleteTimelineKeys()) it.deleteLayers() }
        c(G.Edit, "Escolher tudo", "Select all", "Ctrl+A") { it.selectAll() }
        c(G.Edit, "Tirar a escolha", "Deselect all", "F2 | Ctrl+Shift+A") { it.clearSelection() }
        c(G.Edit, "Procurar camadas", "Find", "Ctrl+F") { sheet(it, ShellSheet.SearchLayers) }
        c(G.Edit, "Ajustes do app", "Preferences", "Ctrl+Alt+; | Ctrl+,") { com.aurea.aurea.home.PcSettings.open = !com.aurea.aurea.home.PcSettings.open }
        c(G.Edit, "Limpar a memória e o cache", "Purge all memory", "Ctrl+Alt+NumSlash") { it.clearCache() }

        // --- Visualizar ---
        c(G.View, "Aproximar a prévia", "Zoom in (viewer)", ". | Alt+.") { stageZoom(it, 1.25f) }
        c(G.View, "Afastar a prévia", "Zoom out (viewer)", ", | Alt+,") { stageZoom(it, 1f / 1.25f) }
        c(G.View, "Prévia no encaixe (100 %)", "Fit viewer", "/ | Shift+/ | Alt+/ | Ctrl+Alt+/") { StageView.reset(it) }
        c(G.View, "Resolução inteira", "Full resolution", "Ctrl+J") { it.setPreviewScale(false, 1, 1) }
        c(G.View, "Metade da resolução", "Half resolution", "Ctrl+Shift+J") { it.setPreviewScale(false, 1, 2) }
        c(G.View, "Um quarto da resolução", "Quarter resolution", "Ctrl+Alt+Shift+J") { it.setPreviewScale(false, 1, 4) }
        c(G.View, "Resolução automática", "Auto resolution", "Ctrl+Alt+J") { it.setPreviewScale(true) }
        c(G.View, "Grade", "Grid", "Ctrl+'") { ViewModes.grid = !ViewModes.grid }
        c(G.View, "Esconder as alças da camada", "Hide layer controls", "Ctrl+Shift+H") { ViewModes.hideOverlay = !ViewModes.hideOverlay }
        c(G.View, "Prévia em tela cheia", "Maximize viewer", "`") { ui?.let { u -> u.fullscreen = !u.fullscreen } }
        c(G.View, "Informações (desempenho)", "Info panel (performance)", "Ctrl+2") { it.toggleHud() }
        for (n in 0..3) {
            c(G.View, "Mostrar o instantâneo ${n + 1} (segure)", "Show snapshot ${n + 1} (hold)", "F${5 + n}") { }
            c(G.View, "Tirar o instantâneo ${n + 1}", "Take snapshot ${n + 1}", "Shift+F${5 + n}") { takeSnapshot(it, n) }
            c(G.View, "Apagar o instantâneo ${n + 1}", "Purge snapshot ${n + 1}", "Ctrl+Shift+F${5 + n}") { snapshots[n] = null }
        }
        c(G.View, "Copiar o quadro", "Copy frame to clipboard", "Ctrl+Alt+Shift+F5") { copyFrame(it) }

        // --- Ferramentas ---
        c(G.Tools, "Seleção (sai do desenho e da máscara)", "Selection tool", "V") { s ->
            s.chooseVectorTool(0); s.maskEdit = null; ui?.let { u -> if (u.panel == EditorPanel.Drawing || u.panel == EditorPanel.Mask) u.panel = null }
        }
        c(G.Tools, "Girar (gizmo)", "Rotation tool", "W") { transform(it, TransformTab.Girar); it.followTransformTab(GIZMO_ROTATE) }
        c(G.Tools, "Trocar o gizmo (mover · girar · escala)", "Gizmo mode", "Shift+V") { it.cycleGizmoTool() }
        c(G.Tools, "Ancoragem (Pan Behind)", "Pan Behind tool", "Y") { transform(it, TransformTab.Pivo) }
        c(G.Tools, "Máscara retangular", "Rectangle mask tool", "Q | Shift+Q") { s -> if (s.primary != null) { s.addMaskPreset(0); panel(s, EditorPanel.Mask, toggle = false) } }
        c(G.Tools, "Caneta (máscara)", "Pen tool", "G | Shift+G") { s -> if (s.primary != null) { s.startMaskDrawing(); panel(s, EditorPanel.Mask, toggle = false) } }
        c(G.Tools, "Pincel (desenho)", "Brush tool", "Ctrl+B") { s -> ui?.let { u -> openAdd(s, u, com.aurea.aurea.editor.AddTab.Draw) } }
        c(G.Tools, "Roto Brush (máscara)", "Roto Brush", "Alt+W") { panel(it, EditorPanel.Mask, toggle = false) }
        c(G.Tools, "Pinos (editar pontos)", "Puppet pin tool", "Ctrl+P") { panel(it, EditorPanel.EditPoints, toggle = false) }

        // --- Painéis e janelas ---
        c(G.Panels, "Controles de efeitos", "Effect Controls", "F3 | Ctrl+Shift+T") { panel(it, EditorPanel.Effects) }
        c(G.Panels, "Efeitos e predefinições", "Effects & Presets", "Ctrl+5") { ui?.effectsBrowser = true }
        c(G.Panels, "Adicionar (ferramentas)", "Tools", "Ctrl+1") { s -> ui?.let { u -> openAdd(s, u) } }
        c(G.Panels, "Projeto (mídia)", "Project (media)", "Ctrl+0") { ui?.mediaBrowser = true }
        c(G.Panels, "Timeline (fecha o painel)", "Timeline (close panel)", "Ctrl+3") { ui?.panel = null }
        c(G.Panels, "Áudio", "Audio", "Ctrl+4") { panel(it, EditorPanel.Audio, toggle = false) }
        c(G.Panels, "Caractere (texto)", "Character", "Ctrl+6") { panel(it, EditorPanel.Text, toggle = false) }
        c(G.Panels, "Parágrafo (layout do texto)", "Paragraph", "Ctrl+7") { panel(it, EditorPanel.TextLayout, toggle = false) }
        c(G.Panels, "Pintura e pincéis (desenho)", "Paint and Brushes", "Ctrl+8 | Ctrl+9") { s -> ui?.let { u -> openAdd(s, u, com.aurea.aurea.editor.AddTab.Draw) } }
        c(G.Panels, "Lista de atalhos", "Keyboard shortcuts", "F1 | Ctrl+Alt+'") { PcShortcuts.helpOpen = !PcShortcuts.helpOpen }

        // --- Projeto e arquivo ---
        c(G.Project, "Salvar", "Save", "Ctrl+S") { it.saveProject { PcToasts.show(PcApp.context.getString(com.aurea.aurea.R.string.pc_saved), false) } }
        c(G.Project, "Salvar uma cópia", "Save as / increment and save", "Ctrl+Shift+S | Ctrl+Alt+Shift+S") { s ->
            s.saveProject { s.project.path?.let { s.duplicateProject(it) }; toast("Cópia salva nos projetos", "Copy saved to projects") }
        }
        c(G.Project, "Salvar o quadro como PNG…", "Save frame as…", "Ctrl+Alt+S") { saveFrame(it) }
        c(G.Project, "Importar", "Import", "Ctrl+I | Ctrl+Alt+I") { ui?.mediaBrowser = true }
        c(G.Project, "Trocar a mídia…", "Replace footage…", "Ctrl+H") { replaceFootage(it) }
        c(G.Project, "Abrir o original", "Edit original", "Ctrl+E") { editOriginal(it) }
        c(G.Project, "Exportar", "Render / export", "Ctrl+M | Ctrl+Shift+/ | Ctrl+Alt+M | Ctrl+Alt+0") { s -> if (s.playing) s.pause(); ui?.exporting = true }
        c(G.Project, "Ajustes da composição", "Composition settings", "Ctrl+K | Ctrl+Alt+Shift+K") { sheet(it, ShellSheet.ProjectSettings) }
        c(G.Project, "Fechar o projeto", "Close project", "Ctrl+W | Ctrl+Alt+W | Ctrl+Shift+W | Ctrl+O | Ctrl+Alt+N") { s ->
            s.saveProject { s.closeProject() }
        }
        c(G.Project, "Sair do Aurea", "Quit", "Ctrl+Q") { PcApp.closeRequested = true }

        // --- Texto (escrevendo) ---
        t("Alinhar à esquerda", "Align left", "Ctrl+Shift+L") { it.setTextAlignment(0) }
        t("Centralizar", "Align center", "Ctrl+Shift+C") { it.setTextAlignment(1) }
        t("Alinhar à direita", "Align right", "Ctrl+Shift+R") { it.setTextAlignment(2) }
        t("Fonte +2", "Font size +2", "Ctrl+Shift+.") { textSize(it, 2f) }
        t("Fonte −2", "Font size −2", "Ctrl+Shift+,") { textSize(it, -2f) }
        t("Fonte +10", "Font size +10", "Ctrl+Alt+Shift+.") { textSize(it, 10f) }
        t("Fonte −10", "Font size −10", "Ctrl+Alt+Shift+,") { textSize(it, -10f) }
        t("Espaço entre letras +", "Tracking +", "Alt+Right") { textStyle(it, 19, 1f) }
        t("Espaço entre letras −", "Tracking −", "Alt+Left") { textStyle(it, 19, -1f) }
        t("Espaço entre letras ++", "Tracking ++", "Ctrl+Alt+Right") { textStyle(it, 19, 5f) }
        t("Espaço entre letras −−", "Tracking −−", "Ctrl+Alt+Left") { textStyle(it, 19, -5f) }
        t("Entrelinha +", "Leading +", "Alt+Down") { textStyle(it, 18, 0.02f) }
        t("Entrelinha −", "Leading −", "Alt+Up") { textStyle(it, 18, -0.02f) }
        t("Entrelinha ++", "Leading ++", "Ctrl+Alt+Down") { textStyle(it, 18, 0.1f) }
        t("Entrelinha −−", "Leading −−", "Ctrl+Alt+Up") { textStyle(it, 18, -0.1f) }
        t("Zerar o espaço entre letras", "Reset tracking", "Ctrl+Shift+Q") { textStyle(it, 19, null, 0f) }
        t("Entrelinha automática", "Auto leading", "Ctrl+Alt+Shift+A") { textStyle(it, 18, null, 1f) }
        t("Terminar o texto", "Commit text", "NumEnter | Ctrl+Enter") { it.closeTextEdit() }
    }

    /** Comandos do AE que o Aurea não tem (aparecem na folha, sem ação). */
    private val missing: List<Pair<String, Pair<String, String>>> = listOf(
        "Alt+1…6  ·  Alt+X" to ("Canais R/G/B/alfa e raio X da prévia" to "Show channels and X-ray"),
        "Ctrl+Alt+1…5" to ("Prévias rápidas (adaptativa, rascunho 3D, arame)" to "Fast previews"),
        "F10–F12  ·  Shift+F10–F12" to ("Vistas 3D e espaços de trabalho (F11 é tela cheia)" to "3D views and workspaces (F11 is full screen)"),
        "Ctrl+R  ·  Ctrl+;  ·  '  ·  Ctrl+Shift+'" to ("Réguas, guias e margens seguras (só no Aurea PC padrão)" to "Rulers, guides, safe margins (standard Aurea PC only)"),
        "D  ·  X" to ("Rolar a timeline até o cursor / camada (a timeline do iPad segue o cursor)" to "Scroll timeline (the iPad timeline follows the playhead)"),
        "Alt+Shift+=" to ("Ligar expressão (use o ƒ do painel)" to "Toggle expression (use the panel's ƒ)"),
        "Ctrl+Alt+Shift+E" to ("Aplicar o último efeito" to "Apply last effect"),
        "Ctrl+Alt+F  ·  Ctrl+Alt+Shift+H / G  ·  Ctrl+Alt+Home" to ("Esticar a camada na composição / centralizar a âncora" to "Fit layer to comp / center anchor"),
        "H  ·  Z  ·  C  ·  1/2/3  ·  Shift+D" to ("Mão, lupa, câmera e malha (no iPad: arraste e pinça)" to "Hand, zoom, camera, mesh tools (drag and pinch)"),
        "Ctrl+Alt+P  ·  Ctrl+Alt+G  ·  Ctrl+Alt+L" to ("Proxy, interpretar e reescanear mídia" to "Proxy, interpret and rescan footage"),
        "Ctrl+/  ·  Alt+\\  ·  \\  ·  Tab  ·  Ctrl+Shift+F11" to ("Painel Projeto, fluxograma e mini fluxograma" to "Project panel, flowcharts"),
        "Alt+Shift+N  ·  Alt+Shift+, / ." to ("Novo visualizador e troca de abas" to "New viewer and panel tabs"),
        "Num 1–9 (Pintura)  ·  D/X (Pintura)" to ("Opacidade e fluxo do pincel" to "Paint opacity and flow"),
        "Ctrl+Alt+Shift+O / P / D" to ("Bridge, projeto e script recentes" to "Bridge, recent project and script"),
        "Ctrl+Shift+K (texto)  ·  Shift+Alt+↑/↓  ·  Ctrl+Shift+=" to ("Caixa alta, linha de base e sobrescrito" to "All caps, baseline shift, superscript"),
    )

    // ---- Teclas chegando --------------------------------------------------------------------

    /** Chamado pelo PcShortcuts na interface do iPad. */
    fun handle(e: KeyEvent, store: EditorStore): Boolean {
        val awt = e.awtEventOrNull ?: return false
        val code = awt.keyCode
        // Instantâneo à mostra só enquanto a tecla está apertada, como no AE.
        if (e.type == KeyEventType.KeyUp) {
            if (code in Awt.VK_F5..Awt.VK_F8) { shown = null; return true }
            return false
        }
        if (e.type != KeyEventType.KeyDown) return false
        val ctrl = awt.isControlDown
        val shift = awt.isShiftDown
        val alt = awt.isAltDown
        val ext = awt.extendedKeyCode
        val loc = awt.keyLocation
        val typing = PcTyping.active || store.textEditLayer != null
        if (keyLog) PcLog.write('I', "AeKeys", "code=$code ext=$ext loc=$loc ctrl=$ctrl shift=$shift alt=$alt typing=$typing tela=${store.screen} camada=${store.primary}", null)
        // A lista de atalhos e os Ajustes valem em qualquer tela.
        val global = cmds.firstOrNull { it.global &&
            it.chords.any { c -> matches(c, code, ext, loc, ctrl, shift, alt) } }
        if (global != null) { global.run(store); return true }
        if (com.aurea.aurea.home.PcSettings.open || PcShortcuts.helpOpen) return false
        if (store.screen == Screen.Home) {
            if (ctrl && !shift && !alt && code == Awt.VK_Q) { PcApp.closeRequested = true; return true }
            return false
        }
        if (store.screen != Screen.Editor) return false
        if (!typing && !ctrl && !shift && !alt && code in Awt.VK_F5..Awt.VK_F8) {
            val n = code - Awt.VK_F5
            snapshots[n]?.let { shown = n to it } ?: toast("Sem instantâneo ${n + 1} (Shift+F${n + 5} tira)", "No snapshot ${n + 1} (Shift+F${n + 5} takes one)")
            return true
        }
        val hit = cmds.firstOrNull { it.text == typing && it.chords.any { c -> matches(c, code, ext, loc, ctrl, shift, alt) } }
            // Escrevendo: Ctrl+S ainda salva.
            ?: cmds.firstOrNull { typing && it.group == G.Project && it.spec == "Ctrl+S" && ctrl && !shift && !alt && code == Awt.VK_S }
            ?: return false
        hit.run(store)
        return true
    }

    // ---- A folha (F1) -------------------------------------------------------------------------

    @Composable
    fun KeyList(columns: Int) {
        val groups = cmds.groupBy { it.group }.toList() + (null to emptyList())
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(24.dp)) {
            groups.chunked((groups.size + columns - 1) / columns).forEach { column ->
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                    column.forEach { (group, rows) ->
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            val title = group?.let { if (pt) it.pt else it.en } ?: if (pt) "Sem equivalente no Aurea" else "Not in Aurea"
                            Text(title.uppercase(), color = AureaColors.Subtle, fontSize = 11.sp, fontWeight = FontWeight.SemiBold)
                            val lines = if (group == null) missing.map { it.first to (if (pt) it.second.first else it.second.second) }
                            else rows.map { it.keys to (if (pt) it.pt else it.en) }
                            lines.forEach { (keys, label) ->
                                androidx.compose.foundation.layout.FlowRow(Modifier.fillMaxWidth(), Arrangement.SpaceBetween, Arrangement.spacedBy(3.dp)) {
                                    Text(label, color = if (group == null) AureaColors.Muted else AureaColors.Text, fontSize = 13.sp, modifier = Modifier.padding(end = 8.dp))
                                    Text(keys, color = if (group == null) AureaColors.Muted else AureaColors.Keyframe, fontSize = 12.sp, fontFamily = FontFamily.Monospace,
                                        modifier = Modifier.background(AureaColors.Chip, RoundedCornerShape(6.dp)).padding(horizontal = 8.dp, vertical = 3.dp))
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    /** Quantos comandos do AE têm ação no Aurea (para o teste e o relatório). */
    val count: Int get() = cmds.size
}
