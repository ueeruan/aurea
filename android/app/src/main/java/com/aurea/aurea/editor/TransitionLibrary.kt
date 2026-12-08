package com.aurea.aurea.editor

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.aurea.aurea.R
import com.aurea.aurea.engine.LayerRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import java.text.Normalizer
import kotlin.math.abs
import kotlin.math.roundToInt

private enum class TransitionFamily(val key: String, val label: Int) {
    Camera("camera", R.string.om_add_camera),
    Pan("pan", R.string.cut_library_pan),
    Glitch("glitch", R.string.cat_glitch),
}

private const val DistortionZoomGroup = "Distortion zoom"
private const val DistortionZoomFilter = 4
private val TransitionFilterOrder = listOf(0, 1, DistortionZoomFilter, 2, 3)

private enum class TransitionSpeed(val label: String, val rate: Float) {
    Half("½×", 0.5f), Normal("1×", 1f), Double("2×", 2f),
}

private data class TransitionPreset(
    val id: Int,
    val legacyId: Int?,
    val family: TransitionFamily,
    val groupKey: String,
    val group: String,
    val name: String,
    val duration: Double,
)

private data class TransitionSection(val family: TransitionFamily, val group: String, val presets: List<TransitionPreset>)

private val SearchMarks = Regex("\\p{M}+")
private val SearchSpaces = Regex("\\s+")

private fun searchable(text: String): String = Normalizer.normalize(text, Normalizer.Form.NFD)
    .replace(SearchMarks, "").lowercase()

private data class LibraryCut(val outgoing: LayerRow, val incoming: LayerRow) {
    val frame: Int get() = incoming.startFrame
}

private fun resolveLibraryCut(rows: List<LayerRow>, selection: Set<Long>, frame: Int, fixed: Pair<Long, Long>?): LibraryCut? {
    val clips = rows.filter { (it.kind == 1 || it.kind == 2 || it.kind == 12) &&
        it.visible && !it.locked && !it.guide && !it.adjustment && it.startFrame < it.endFrame }
    fun pair(outgoing: LayerRow?, incoming: LayerRow?): LibraryCut? =
        if (outgoing != null && incoming != null && outgoing.endFrame == incoming.startFrame) LibraryCut(outgoing, incoming) else null
    if (fixed != null) return pair(clips.find { it.id == fixed.first }, clips.find { it.id == fixed.second })
    if (selection.size > 1) {
        if (selection.size != 2) return null
        val (outgoing, incoming) = clips.filter { it.id in selection }.sortedBy { it.startFrame }
            .takeIf { it.size == 2 } ?: return null
        return pair(outgoing, incoming)
    }
    val only = selection.singleOrNull()
    if (only != null) {
        val clip = clips.find { it.id == only } ?: return null
        if (clip.trackId != 0) {
            val left = clips.singleOrNull { it.trackId == clip.trackId && it.endFrame == clip.startFrame }
            val right = clips.singleOrNull { it.trackId == clip.trackId && it.startFrame == clip.endFrame }
            val adjacent = listOfNotNull(pair(left, clip), pair(clip, right)).sortedBy { abs(it.frame.toLong() - frame) }
            if (adjacent.size == 1) return adjacent.first()
            if (adjacent.size == 2 && abs(adjacent[0].frame.toLong() - frame) != abs(adjacent[1].frame.toLong() - frame))
                return adjacent.first()
        }
        return when (frame) {
            clip.startFrame -> pair(clips.singleOrNull { it.endFrame == frame }, clip)
            clip.endFrame -> pair(clip, clips.singleOrNull { it.startFrame == frame })
            else -> null
        }
    }
    val outgoing = clips.filter { it.endFrame == frame }
    val incoming = clips.filter { it.startFrame == frame }
    val onTrack = incoming.groupBy { it.trackId }
    val matches = outgoing.mapNotNull { clip ->
        if (clip.trackId == 0) null else pair(clip, onTrack[clip.trackId]?.singleOrNull())
    }
    return if (matches.isNotEmpty()) matches.singleOrNull() else pair(outgoing.singleOrNull(), incoming.singleOrNull())
}

private fun readTransitionPresets(json: String, portuguese: Boolean): List<TransitionPreset> {
    val array = JSONArray(json)
    return (0 until array.length()).map { index ->
        val item = array.getJSONObject(index)
        val family = TransitionFamily.entries.first { it.key == item.getString("category") }
        val duration = item.optDouble("duration", 0.5).takeIf { it.isFinite() && it > 0 } ?: 0.5
        val group = item.getString("group")
        val name = item.getString("name")
        TransitionPreset(item.getInt("id"), item.optInt("legacyId").takeIf { it > 0 }, family, group,
            if (portuguese) item.optString("groupPt", group) else group,
            if (portuguese) item.optString("namePt", name) else name, duration)
    }
}

@Composable
internal fun TransitionLibraryDialog(
    store: EditorStore,
    fixedCut: Pair<Long, Long>? = null,
    onDismiss: () -> Unit,
    onApply: () -> Unit,
) = Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
    TransitionLibrary(store, fixedCut, onDismiss = onDismiss, onApply = onApply)
}

/** O conteúdo da biblioteca; [inline] = fixa na lateral (Aurea PC), seguindo o cabeçote parado. */
@Composable
internal fun TransitionLibrary(
    store: EditorStore,
    fixedCut: Pair<Long, Long>? = null,
    inline: Boolean = false,
    onDismiss: () -> Unit,
    onApply: () -> Unit,
) {
    val context = LocalContext.current
    val locale = LocalConfiguration.current.locales[0]
    val portuguese = locale.language == "pt"
    val presets by produceState<List<TransitionPreset>?>(null, context, portuguese) {
        value = withContext(Dispatchers.IO) {
            runCatching {
                context.assets.open("transition_catalog.json").bufferedReader().use { readTransitionPresets(it.readText(), portuguese) }
            }.getOrElse { emptyList() }
        }
    }
    val entryFrame = remember(store, fixedCut, if (inline && !store.playing) store.playhead else 0) { store.playhead }
    LaunchedEffect(store) { if (store.playing && !inline) store.pause() }
    val cut = remember(store.layers, store.selection, entryFrame, fixedCut) {
        resolveLibraryCut(store.layers, store.selection, entryFrame, fixedCut)
    }
    val current = remember(cut?.incoming?.id) { cut?.incoming?.id?.let(store::cutTransition) }
    val adjustment = remember(cut?.incoming?.id) { cut?.incoming?.id?.let(store::cutTransitionLayer) }
    val applied = remember(adjustment) { adjustment?.let(store::cutTransitionLayerInfo) }
    val locked = adjustment != null && store.layers.any { it.id == adjustment && it.locked }
    var query by rememberSaveable { mutableStateOf("") }
    var family by rememberSaveable { mutableIntStateOf(0) }
    var speedOverride by rememberSaveable { mutableIntStateOf(-1) }
    var pickedId by rememberSaveable { mutableStateOf<Int?>(null) }
    val appliedPreset = presets?.firstOrNull { it.id == applied?.preset }
    val restoredSpeed = if (applied != null && appliedPreset != null) {
        val fps = store.project.fps.takeIf { it > 0f } ?: 30f
        TransitionSpeed.entries.minBy { choice ->
            abs((appliedPreset.duration * fps / choice.rate).roundToInt().coerceAtLeast(1) - applied.frames)
        }
    } else TransitionSpeed.Normal
    val speed = TransitionSpeed.entries.getOrNull(speedOverride) ?: restoredSpeed
    val picked = presets?.let { rows ->
        rows.firstOrNull { it.id == pickedId }
            ?: rows.firstOrNull { it.id == current || it.legacyId != null && it.legacyId == current }
    }
    val playback = rememberTransitionGridPlayback(speed.rate)
    val zoomLabel = stringResource(R.string.cut_library_distortion_zoom)
    val familyLabels = listOf(stringResource(R.string.common_all)) + TransitionFamily.entries.map { stringResource(it.label) }
    val indexed = remember(presets, familyLabels, zoomLabel) {
        presets.orEmpty().map { preset ->
            val familyName = familyLabels[preset.family.ordinal + 1]
            val special = if (preset.groupKey == DistortionZoomGroup) zoomLabel else ""
            preset to searchable("${preset.name} ${preset.group} ${preset.groupKey} $familyName $special")
        }
    }
    val matches = remember(indexed, family, query) {
        val terms = searchable(query.trim()).split(SearchSpaces).filter(String::isNotEmpty)
        indexed.asSequence().filter { (preset, text) ->
            val belongs = when (family) {
                0 -> true
                DistortionZoomFilter -> preset.groupKey == DistortionZoomGroup
                else -> preset.family.ordinal + 1 == family
            }
            belongs && terms.all { text.contains(it) }
        }.map { it.first }.groupBy { it.family to it.group }.values
            .sortedBy { if (it.first().groupKey == DistortionZoomGroup) 0 else 1 }
            .map { TransitionSection(it.first().family, it.first().group, it) }
    }
    run {
        val focus = LocalFocusManager.current
        BoxWithConstraints(Modifier.fillMaxSize().background(AureaColors.Background).statusBarsPadding()
            .navigationBarsPadding().imePadding().testTag("transition.library")) {
            val columns = ((maxWidth.value - 22f) / 164f).toInt().coerceIn(2, 6)
            val compact = maxWidth < 320.dp
            Column(Modifier.fillMaxSize()) {
                TransitionLibraryHeader(speed, onSpeed = { speedOverride = it.ordinal }, onDismiss = onDismiss)
                TransitionSearch(query) { query = it }
                LazyRow(Modifier.fillMaxWidth().padding(top = 5.dp).testTag("transition.library.families"),
                    contentPadding = PaddingValues(horizontal = 16.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    items(TransitionFilterOrder.size) { order ->
                        val index = TransitionFilterOrder[order]
                        val label = if (index == DistortionZoomFilter) zoomLabel else familyLabels[index]
                        TransitionOption(label, "transition.family.$index", family == index) {
                            focus.clearFocus()
                            family = index
                        }
                    }
                }
                Box(Modifier.fillMaxWidth().weight(1f).testTag("transition.preview.rate.${speed.rate}")) {
                    TransitionResults(matches, familyLabels, family, query, presets?.isEmpty(), columns,
                        picked?.id, current, playback, Modifier.fillMaxSize()) { selected ->
                        focus.clearFocus()
                        pickedId = selected.id
                    }
                }
                TransitionApplyBar(cut, picked?.name, locked, compact = compact) {
                    if (cut != null && picked != null && store.setCutTransition(cut.outgoing.id, cut.incoming.id,
                            picked.id, picked.duration / speed.rate, picked.name)) {
                        store.seek(cut.frame)
                        store.cutTransitionLayer(cut.incoming.id)?.let { store.select(it) }
                        store.showToast(context.getString(R.string.edit_transition_applied, picked.name))
                        onApply()
                    } else store.showToast(context.getString(R.string.cut_library_apply_failed))
                }
            }
        }
    }
}

@Composable
private fun TransitionLibraryHeader(speed: TransitionSpeed, onSpeed: (TransitionSpeed) -> Unit, onDismiss: () -> Unit) {
    val back = stringResource(R.string.common_back)
    Row(Modifier.fillMaxWidth().padding(start = 6.dp, end = 16.dp, bottom = 5.dp).heightIn(min = 54.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(44.dp).clip(CircleShape).testTag("transition.library.back")
            .semantics { contentDescription = back }.tocavel(onClick = onDismiss), contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.ChevronLeft, 19.dp, AureaColors.Text)
        }
        Text(stringResource(R.string.ae_transitions), modifier = Modifier.weight(1f).semantics { heading() },
            style = AureaType.of(22f, FontWeight.W700), maxLines = 2, overflow = TextOverflow.Ellipsis)
        TransitionSpeedControl(speed, onSpeed)
    }
}

@Composable
private fun TransitionSpeedControl(speed: TransitionSpeed, onChange: (TransitionSpeed) -> Unit) {
    val label = stringResource(R.string.fxl_speed)
    Row(Modifier.clip(RoundedCornerShape(12.dp)).background(AureaColors.SurfaceHigh)
        .semantics { contentDescription = label },
        verticalAlignment = Alignment.CenterVertically) {
        TransitionSpeed.entries.forEach { option ->
            val active = speed == option
            Box(Modifier.width(44.dp).heightIn(min = 44.dp).testTag("transition.duration.${option.ordinal}")
                .semantics { selected = active }.tocavel(role = Role.RadioButton, onClick = { onChange(option) })
                .padding(3.dp).clip(RoundedCornerShape(9.dp))
                .then(if (active) Modifier.background(AureaColors.AccentDim) else Modifier),
                contentAlignment = Alignment.Center) {
                Text(option.label, style = AureaType.of(12f, FontWeight.W700,
                    color = if (active) AureaColors.Accent else AureaColors.Muted), maxLines = 1)
            }
        }
    }
}

@Composable
private fun TransitionResults(
    sections: List<TransitionSection>, familyLabels: List<String>, family: Int, query: String,
    catalogEmpty: Boolean?, columns: Int, pickedId: Int?, appliedId: Int?, playback: TransitionGridPlayback,
    modifier: Modifier, onSelect: (TransitionPreset) -> Unit,
) {
    val gridState = rememberLazyGridState()
    if (sections.isEmpty()) {
        Box(modifier.fillMaxWidth().padding(16.dp), contentAlignment = Alignment.Center) {
            if (catalogEmpty == null) CircularProgressIndicator(Modifier.size(24.dp), color = AureaColors.Accent)
            else Text(stringResource(if (catalogEmpty) R.string.cut_library_unavailable else R.string.cut_library_no_results),
                modifier = Modifier.testTag("transition.library.empty"), textAlign = TextAlign.Center,
                style = AureaType.of(13f, color = AureaColors.Muted))
        }
        return
    }
    LaunchedEffect(query, family) { gridState.scrollToItem(0) }
    val visibleIds by remember(gridState) {
        derivedStateOf {
            buildSet {
                gridState.layoutInfo.visibleItemsInfo.forEach { item -> (item.key as? Int)?.let { add(it) } }
            }
        }
    }
    LazyVerticalGrid(columns = GridCells.Fixed(columns), state = gridState,
        modifier = modifier.fillMaxWidth().testTag("transition.library.results"),
        contentPadding = PaddingValues(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 16.dp),
        verticalArrangement = Arrangement.spacedBy(10.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        sections.forEach { section ->
            item(key = "section.${section.family.key}.${section.group}", span = { GridItemSpan(maxLineSpan) }) {
                Text(if (family == 0) "${familyLabels[section.family.ordinal + 1]} · ${section.group}" else section.group,
                    modifier = Modifier.padding(top = 8.dp).semantics { heading() },
                    style = AureaType.of(15f, FontWeight.W700, color = AureaColors.Text))
            }
            items(section.presets, key = { it.id }) { preset ->
                val applied = preset.id == appliedId || preset.legacyId != null && preset.legacyId == appliedId
                TransitionCard(preset, picked = preset.id == pickedId, applied = applied,
                    visible = preset.id in visibleIds, playback = playback) { onSelect(preset) }
            }
        }
    }
}

@Composable
private fun TransitionCard(
    preset: TransitionPreset, picked: Boolean, applied: Boolean, visible: Boolean,
    playback: TransitionGridPlayback, onSelect: () -> Unit,
) {
    val shape = RoundedCornerShape(14.dp)
    Column(Modifier.fillMaxWidth().clip(shape)
        .background(if (picked) AureaColors.AccentDim else AureaColors.Surface)
        .border(if (picked) 2.dp else 1.dp, if (picked) AureaColors.Accent else AureaColors.Border, shape)
        .testTag("transition.preset.${preset.id}").semantics { selected = picked }
        .tocavel(role = Role.RadioButton, haptic = true, onClick = onSelect)) {
        Box(Modifier.fillMaxWidth().aspectRatio(16f / 9f).background(AureaColors.Stage)) {
            TransitionGridPreview(preset.id, visible, playback, Modifier.fillMaxSize())
            if (picked || applied) {
                Box(Modifier.align(Alignment.TopEnd).padding(7.dp).size(23.dp).clip(CircleShape)
                    .background(if (picked) AureaColors.Action else AureaColors.ImageScrim),
                    contentAlignment = Alignment.Center) {
                    CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 12.dp, if (picked) AureaColors.OnAction else AureaColors.OnImage)
                }
            }
        }
        Text(preset.name, modifier = Modifier.fillMaxWidth().padding(horizontal = 10.dp, vertical = 7.dp),
            style = AureaType.of(13f, FontWeight.W600), minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun TransitionApplyBar(cut: LibraryCut?, presetName: String?, locked: Boolean, compact: Boolean, onApply: () -> Unit) {
    val enabled = cut != null && presetName != null && !locked
    val bar = Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 9.dp)
    val target: @Composable (Modifier) -> Unit = { modifier ->
        val label = when {
            locked -> stringResource(R.string.editor_camada_bloqueada)
            cut == null -> stringResource(R.string.cut_library_target)
            else -> stringResource(R.string.edit_transition_between, cut.outgoing.name, cut.incoming.name)
        }
        Column(modifier, verticalArrangement = Arrangement.spacedBy(2.dp)) {
            if (presetName != null) {
                Text(presetName, style = AureaType.of(13f, FontWeight.W700), maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            Text(label, modifier = Modifier.testTag("transition.library.target"),
                style = AureaType.of(12f, color = AureaColors.Muted), maxLines = 2, overflow = TextOverflow.Ellipsis)
        }
    }
    val button: @Composable (Modifier) -> Unit = { modifier ->
        Box(modifier.heightIn(min = 48.dp).clip(RoundedCornerShape(13.dp))
            .background(if (enabled) AureaColors.Action else AureaColors.Chip).testTag("transition.library.apply")
            .tocavel(enabled = enabled, haptic = true, onClick = onApply).padding(horizontal = 16.dp), contentAlignment = Alignment.Center) {
            Text(stringResource(R.string.cut_library_apply), style = AureaType.of(15f, FontWeight.W700,
                color = if (enabled) AureaColors.OnAction else AureaColors.Muted), textAlign = TextAlign.Center, maxLines = 2)
        }
    }
    Column(Modifier.fillMaxWidth().background(AureaColors.Surface)) {
        HorizontalDivider(color = AureaColors.Border)
        if (compact) {
            Column(bar, verticalArrangement = Arrangement.spacedBy(7.dp)) {
                target(Modifier.fillMaxWidth())
                button(Modifier.fillMaxWidth())
            }
        } else {
            Row(bar, horizontalArrangement = Arrangement.spacedBy(12.dp), verticalAlignment = Alignment.CenterVertically) {
                target(Modifier.weight(1f))
                button(Modifier.widthIn(max = 170.dp))
            }
        }
    }
}

@Composable
private fun TransitionSearch(query: String, onQuery: (String) -> Unit) {
    val label = stringResource(R.string.common_search)
    val focus = LocalFocusManager.current
    Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp).heightIn(min = 44.dp)
        .clip(RoundedCornerShape(12.dp)).background(AureaColors.SurfaceHigh).padding(horizontal = 12.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        CupertinoIcon(CupertinoGlyph.Search, 16.dp, AureaColors.Muted)
        BasicTextField(query, onQuery, singleLine = true, textStyle = AureaType.of(14f, color = AureaColors.Text),
            cursorBrush = SolidColor(AureaColors.Accent), keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
            keyboardActions = KeyboardActions(onSearch = { focus.clearFocus() }),
            modifier = Modifier.weight(1f).testTag("transition.library.search")
                .semantics { contentDescription = label },
            decorationBox = { field ->
                Box {
                    if (query.isEmpty()) Text(label, style = AureaType.of(14f, color = AureaColors.Muted))
                    field()
                }
            })
    }
}

@Composable
private fun TransitionOption(label: String, tag: String, active: Boolean, action: () -> Unit) {
    Box(Modifier.heightIn(min = 44.dp).testTag(tag).semantics { selected = active }
        .tocavel(role = Role.RadioButton, onClick = action).padding(vertical = 5.dp),
        contentAlignment = Alignment.Center) {
        val shape = RoundedCornerShape(18.dp)
        Text(label, maxLines = 1, modifier = Modifier
            .background(if (active) AureaColors.AccentDim else AureaColors.Surface, shape)
            .border(1.dp, if (active) AureaColors.Accent else AureaColors.Border, shape)
            .padding(horizontal = 12.dp, vertical = 7.dp),
            style = AureaType.of(12f, FontWeight.W700, color = if (active) AureaColors.Accent else AureaColors.Muted))
    }
}
