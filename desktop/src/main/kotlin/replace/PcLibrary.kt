package com.aurea.aurea.editor

import android.net.Uri
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitTouchSlopOrCancellation
import androidx.compose.foundation.gestures.drag
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChange
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.panels.EditorPanel
import com.aurea.aurea.editor.timeline.TimelinePlatform
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.tocavel
import com.aurea.pc.PcApp
import com.aurea.pc.PcFileDialogs
import java.io.File
import kotlin.math.roundToInt
import kotlinx.coroutines.launch
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** As abas da biblioteca fixa: o que entra no projeto, sempre à mão. */
internal enum class PcLib(val icon: EditIcon, val label: Int, val tab: AddTab? = null) {
    Media(EditIcon.Media, R.string.studio_media),
    Audio(EditIcon.Music, R.string.sh_add_tab_audio),
    Effects(EditIcon.Effects, R.string.pc_library_effects),
    Transitions(EditIcon.Fade, R.string.ae_transitions),
    Text(EditIcon.Text, R.string.edit_dock_text),
    Shapes(EditIcon.Shapes, R.string.studio_shapes, AddTab.Shape),
    Elements(EditIcon.Particles, R.string.sh_add_tab_element, AddTab.Element),
    Models(EditIcon.Cube, R.string.studio_models, AddTab.Model3D),
    Draw(EditIcon.Draw, R.string.sh_add_tab_draw, AddTab.Draw),
    Vector(EditIcon.Vector, R.string.sh_add_tab_vector, AddTab.Vector);

    companion object {
        /** A aba que mostra o que o "adicionar" do celular pede. */
        fun of(tab: AddTab) = when (tab) {
            AddTab.Media -> Media
            AddTab.Audio -> Audio
            AddTab.Text, AddTab.TextPresets -> Text
            else -> entries.firstOrNull { it.tab == tab }
        }
    }
}

/**
 * A MÍDIA DO PROJETO (o painel Projeto dos editores de computador): o que já
 * está em uso mais o que foi importado e ainda não entrou nas faixas. Guarda só
 * o caminho dos arquivos, por projeto.
 */
internal object PcBin {
    class Item(val file: File, val name: String) {
        val kind = PickedMedia.kind(android.content.ContentResolver.typeOf(file), file.name)
        val uri: Uri get() = Uri.fromFile(file)
    }

    val items = mutableStateListOf<Item>()
    private var project: String? = null
    private val prefs by lazy { PcApp.context.getSharedPreferences("pc_bin", android.content.Context.MODE_PRIVATE) }

    /** O item arrastado para as faixas e o ponteiro, em px da janela. */
    var dragged by mutableStateOf<Item?>(null)
    var pointer by mutableStateOf(Offset.Zero)
    /** Onde soltar: as faixas e a prévia. */
    var lanes = Rect.Zero
    var stage = Rect.Zero

    suspend fun load(store: EditorStore, path: String) {
        val found = withContext(Dispatchers.IO) {
            val saved = prefs.getString(path.lowercase(), "").orEmpty().split('\n').filter { it.isNotBlank() }.map { File(it) to File(it).name }
            val used = runCatching { store.projectMediaRefs(path) }.getOrNull().orEmpty().toList().chunked(4)
                .filter { it.size == 4 && it[3].toIntOrNull() in 1..3 }.map { File(it[1].removePrefix("file://")) to it[2].ifBlank { File(it[1]).name } }
            (saved + used).filter { it.first.isFile }.distinctBy { it.first.absolutePath.lowercase() }.map { Item(it.first, it.second) }
        }
        if (project != path) { items.clear(); project = path }
        found.forEach { item -> if (items.none { it.file == item.file }) items += item }
    }

    fun add(uris: List<Uri>) {
        uris.mapNotNull { uri -> uri.path?.let(::File)?.takeIf { it.isFile } }.forEach { file -> if (items.none { it.file == file }) items.add(0, Item(file, file.name)) }
        project?.let { prefs.edit().putString(it.lowercase(), items.joinToString("\n") { i -> i.file.absolutePath }).apply() }
    }

    fun pick(audio: Boolean) = PcFileDialogs.open(PcFileDialogs.filterForMimes(if (audio) arrayOf("audio/*") else arrayOf("video/*", "image/*", "audio/*")), multiple = true) { add(it) }

    /** Põe nas faixas: no [frame] pedido ou no cabeçote. */
    fun place(store: EditorStore, uris: List<Uri>, frame: Int? = null, row: Long = 0L) {
        if (uris.isEmpty()) return
        if (store.playing) store.pause()
        if (frame != null) store.seek(frame)
        add(uris)
        val before = store.layers.mapTo(HashSet()) { it.id }
        if (row != 0L) store.arrangeTracks()
        store.importMediaBatch(uris)
        // Cortar: a mídia fica na faixa em que foi solta ou desce para a mais baixa que couber.
        if (!PcPanelLayout.animate) PcApp.scope.launch {
            repeat(600) {
                kotlinx.coroutines.delay(50)
                val made = store.layers.filter { it.id !in before }
                if (made.size < uris.size || store.busyMessage != null) return@repeat
                val on = store.layers.firstOrNull { it.id == row }
                val audio = com.aurea.aurea.ui.theme.LayerType.Audio.kind
                made.forEach {
                    if (on == null || made.size > 1 || (on.kind == audio) != (it.kind == audio) || store.dropClips(listOf(it.id), 0, row) == 0L) studioSettle(store, it.id)
                }
                return@launch
            }
        }
    }

    fun drop(store: EditorStore, at: Offset) {
        val item = dragged ?: return
        dragged = null
        when {
            lanes.contains(at) -> place(store, listOf(item.uri), if (PcPanelLayout.animate) null else TimelinePlatform.frameAt?.invoke(at.x - lanes.left),
                if (PcPanelLayout.animate) 0L else TimelinePlatform.rowAt?.invoke(at.y - lanes.top) ?: 0L)
            stage.contains(at) -> place(store, listOf(item.uri))
        }
    }
}

/** O trilho de abas e o conteúdo da aba, na coluna da esquerda. */
@Composable
internal fun PcLibraryColumn(store: EditorStore, ui: EditorUi, modifier: Modifier) {
    val path = store.project.path
    LaunchedEffect(path, store.layers.size) { if (path != null) PcBin.load(store, path) }
    Row(modifier.background(AureaColors.EditorPanel)) {
        LazyColumn(Modifier.width(66.dp).fillMaxHeight().background(AureaColors.EditorBar), contentPadding = PaddingValues(vertical = 4.dp)) {
            items(PcLib.entries.size) { index ->
                val lib = PcLib.entries[index]
                val on = PcLibraryState.tab == lib
                val tint = if (on) AureaColors.Accent else AureaColors.Text
                val label = stringResource(lib.label)
                Column(Modifier.fillMaxWidth().height(54.dp).semantics(mergeDescendants = true) { contentDescription = label }.tocavel(shrink = 1f) { PcLibraryState.tab = lib },
                    horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.Center) {
                    EditToolIcon(lib.icon, tint, 21.dp)
                    Spacer(Modifier.height(5.dp))
                    Text(label, color = tint, fontSize = 10.5.sp, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = TextAlign.Center, modifier = Modifier.padding(horizontal = 3.dp))
                }
            }
        }
        Box(Modifier.weight(1f).fillMaxHeight()) {
            when (val lib = PcLibraryState.tab) {
                PcLib.Media, PcLib.Audio -> PcBinPanel(store, ui, audio = lib == PcLib.Audio)
                PcLib.Effects -> CompositionLocalProvider(com.aurea.aurea.effects.LocalEffectTapOpensDetail provides false) { com.aurea.aurea.effects.EffectAddSheet(
                    store = store,
                    layerHasAudio = store.detail?.hasAudio == true,
                    onPick = { effect ->
                        // Sem camada escolhida, o efeito vale para tudo: nasce numa camada de ajuste.
                        if (store.primary != null || store.addAdjustmentLayer() != null) {
                            store.addEffect(effect.typeId)
                            openPanel(store, ui, EditorPanel.Effects)
                        }
                    },
                    onTool = { tool -> com.aurea.aurea.editor.panels.openEffectTool(store, { openPanel(store, ui, it) }, tool) },
                    onDismiss = { },
                    inline = true,
                ) }
                PcLib.Transitions -> TransitionLibrary(store, inline = true, onDismiss = { PcLibraryState.tab = PcLib.Media }, onApply = { })
                PcLib.Text -> Column(Modifier.fillMaxSize()) {
                    Row(Modifier.fillMaxWidth().padding(10.dp).height(40.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.AccentDim).tocavel(shrink = 1f) { store.addText() },
                        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.Center) {
                        EditToolIcon(EditIcon.Plus, AureaColors.Accent, 16.dp)
                        Spacer(Modifier.width(8.dp))
                        Text(stringResource(R.string.pc_sc_text), color = AureaColors.Accent, fontSize = 13.sp, fontWeight = FontWeight.SemiBold)
                    }
                    LaunchedEffect(Unit) { ui.addTab = AddTab.TextPresets }
                    if (ui.addTab == AddTab.TextPresets) AddLayerPanel(store, ui, Modifier.fillMaxWidth().weight(1f), chrome = false)
                }
                else -> {
                    LaunchedEffect(lib) { lib.tab?.let { ui.addTab = it } }
                    if (ui.addTab == lib.tab) AddLayerPanel(store, ui, Modifier.fillMaxSize(), chrome = false)
                }
            }
        }
    }
}

@Composable
private fun PcBinPanel(store: EditorStore, ui: EditorUi, audio: Boolean) {
    val shown = PcBin.items.filter { !audio || it.kind == PickedMedia.Kind.Audio }
    PcDropTarget(store, Modifier.fillMaxSize(), onFiles = { uris, _ -> PcBin.add(uris) }) {
        Column(Modifier.fillMaxSize()) {
            Row(Modifier.fillMaxWidth().padding(10.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                BinButton(EditIcon.Plus, stringResource(R.string.pc_import), Modifier.weight(1f)) { PcBin.pick(audio) }
                if (audio) BinButton(EditIcon.Waveform, stringResource(R.string.studio_sounds), Modifier.weight(1f)) { if (store.playing) store.pause(); ui.audioBrowser = true }
            }
            if (shown.isEmpty()) Box(Modifier.fillMaxWidth().weight(1f).padding(24.dp), contentAlignment = Alignment.Center) {
                Text(stringResource(R.string.pc_bin_empty), color = AureaColors.Muted, fontSize = 12.5.sp, textAlign = TextAlign.Center)
            } else LazyVerticalGrid(GridCells.Adaptive(116.dp), Modifier.fillMaxWidth().weight(1f), contentPadding = PaddingValues(start = 10.dp, end = 10.dp, bottom = 10.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                items(shown, key = { it.file.absolutePath }) { item -> BinTile(store, item) }
            }
        }
    }
}

@Composable
private fun BinButton(icon: EditIcon, label: String, modifier: Modifier, onClick: () -> Unit) =
    Row(modifier.height(38.dp).clip(RoundedCornerShape(10.dp)).background(AureaColors.EditorRowPill).tocavel(shrink = 1f, onClick = onClick),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.Center) {
        EditToolIcon(icon, AureaColors.Text, 16.dp)
        Spacer(Modifier.width(8.dp))
        Text(label, color = AureaColors.Text, fontSize = 13.sp, fontWeight = FontWeight.Medium, maxLines = 1)
    }

/** Arrastar leva às faixas; duplo clique ou + põe no cabeçote. */
@Composable
private fun BinTile(store: EditorStore, item: PcBin.Item) {
    val place = remember { arrayOfNulls<LayoutCoordinates>(1) }
    Column(Modifier.onGloballyPositioned { place[0] = it }.pointerInput(item) {
        var last = 0L
        awaitEachGesture {
            val down = awaitFirstDown()
            fun root(p: Offset) = place[0]?.takeIf { it.isAttached }?.localToRoot(p) ?: p
            val moved = awaitTouchSlopOrCancellation(down.id) { change, _ -> change.consume() }
            if (moved == null) {
                val now = System.nanoTime() / 1_000_000
                if (now - last < 400) { last = 0; PcBin.place(store, listOf(item.uri)) } else last = now
                return@awaitEachGesture
            }
            PcBin.pointer = root(moved.position)
            PcBin.dragged = item
            val dropped = drag(down.id) { PcBin.pointer = root(it.position); if (it.positionChange() != Offset.Zero) it.consume() }
            if (dropped) PcBin.drop(store, PcBin.pointer) else PcBin.dragged = null
        }
    }) {
        Box(Modifier.fillMaxWidth().height(68.dp).clip(RoundedCornerShape(8.dp)).background(AureaColors.EditorPanelHigh)) {
            BinPicture(item, Modifier.fillMaxSize())
            Box(Modifier.align(Alignment.BottomEnd).padding(5.dp).size(22.dp).clip(RoundedCornerShape(11.dp)).background(AureaColors.Accent)
                .tocavel(shrink = 1f) { PcBin.place(store, listOf(item.uri)) }, contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Plus, AureaColors.OnAccent, 12.dp) }
        }
        Text(item.name, color = AureaColors.Muted, fontSize = 11.sp, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun BinPicture(item: PcBin.Item, modifier: Modifier) {
    if (item.kind == PickedMedia.Kind.Audio) Box(modifier, contentAlignment = Alignment.Center) { EditToolIcon(EditIcon.Waveform, AureaColors.Accent, 26.dp) }
    else MediaThumb(item.uri, item.kind == PickedMedia.Kind.Video, modifier)
}

/** A miniatura que segue o mouse enquanto a mídia é arrastada. */
@Composable
internal fun PcBinGhost() {
    val item = PcBin.dragged ?: return
    Box(Modifier.offset { IntOffset(PcBin.pointer.x.roundToInt() + 10, PcBin.pointer.y.roundToInt() + 10) }.size(96.dp, 56.dp)
        .clip(RoundedCornerShape(8.dp)).background(AureaColors.EditorPanelHigh).border(1.5.dp, AureaColors.Accent, RoundedCornerShape(8.dp))) { BinPicture(item, Modifier.fillMaxSize()) }
}
