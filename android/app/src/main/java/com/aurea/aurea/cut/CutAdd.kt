package com.aurea.aurea.cut

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.captions.SpeechLanguages
import com.aurea.aurea.editor.AudioEntry
import com.aurea.aurea.editor.MediaItem
import com.aurea.aurea.editor.MediaThumb
import com.aurea.aurea.editor.OmegaAudioLibrary
import com.aurea.aurea.editor.OmegaAudioPreview
import com.aurea.aurea.editor.PickedMedia
import com.aurea.aurea.editor.VoiceTakeRecorder
import com.aurea.aurea.editor.drawShapePreset
import com.aurea.aurea.editor.galleryFull
import com.aurea.aurea.editor.galleryPartial
import com.aurea.aurea.editor.galleryPermissions
import com.aurea.aurea.editor.mediaAlbums
import com.aurea.aurea.editor.mediaDuration
import com.aurea.aurea.editor.mediaItems
import com.aurea.aurea.editor.panels.CaptionSample
import com.aurea.aurea.editor.panels.captionTemplateName
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import kotlin.math.abs
import kotlin.math.roundToInt

// =============================================================================
//  AUREACUT · o que entra no vídeo: mídia, som, voz, figurinha, legenda; e o
//  formato, o fundo e os ajustes do projeto.
// =============================================================================

// --- Fotos e vídeos ---------------------------------------------------------------------

@Composable
internal fun CutMediaPanel(store: EditorStore, state: CutState, panel: CutPanel.Media, done: () -> Unit) {
    val context = LocalContext.current
    var asked by rememberSaveable { mutableStateOf(false) }
    var refresh by remember { mutableIntStateOf(0) }
    fun allowed() = context.galleryFull(false) || context.galleryFull(true) || context.galleryPartial()
    var open by remember { mutableStateOf(allowed()) }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { asked = true; open = allowed(); refresh++ }
    LaunchedEffect(Unit) { if (!open && !asked) ask.launch(galleryPermissions()) }
    val items by produceState<List<MediaItem>?>(null, open, refresh) { value = if (open) withContext(Dispatchers.IO) { mediaItems(context) } else emptyList() }
    var kind by rememberSaveable { mutableIntStateOf(0) }
    var album by rememberSaveable { mutableLongStateOf(0L) }
    val chosen = remember { mutableStateListOf<Uri>() }
    val single = panel.replace != null
    fun use(list: List<Uri>) {
        if (list.isEmpty()) return
        if (panel.replace != null) store.replaceMedia(panel.replace, list.first()) else store.importMediaBatch(list, asOverlay = panel.overlay)
        state.closeAll()
    }
    val files = rememberLauncherForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { use(if (single) it.take(1) else it) }
    val allLabel = stringResource(R.string.ac_all)
    val albums = remember(items, allLabel) { mediaAlbums(items.orEmpty(), allLabel) }
    val shown = remember(items, kind, album) { items.orEmpty().filter { (kind == 0 || it.video == (kind == 1)) && (album == 0L || it.bucketId == album) } }
    val title = stringResource(when { single -> R.string.ac_tool_replace; panel.overlay -> R.string.ac_tool_overlay; else -> R.string.ac_add_media })
    CutPanelFrame(title, "media", done, leading = { CutHeadAction(stringResource(R.string.ac_files), "cut.media.files") { files.launch(PickedMedia.PICKER_TYPES) } }) {
        CutTabs(listOf(allLabel, stringResource(R.string.ac_videos), stringResource(R.string.ac_photos)), kind, "cut.media.kind") { kind = it }
        if (albums.size > 2) CutChips(albums.map { it.name }, albums.indexOfFirst { it.id == album }, "cut.media.album", Modifier.padding(horizontal = 14.dp)) { album = albums[it].id }
        when {
            !open -> Column(Modifier.weight(1f).padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                CutNote(stringResource(R.string.ac_media_permission))
                CutButton(stringResource(R.string.ac_allow), "cut.media.allow", Modifier.fillMaxWidth()) { ask.launch(galleryPermissions()) }
                CutButton(stringResource(R.string.ac_files), "cut.media.files2", Modifier.fillMaxWidth(), strong = false, icon = CutIcon.Folder) { files.launch(PickedMedia.PICKER_TYPES) }
            }
            items == null -> Box(Modifier.weight(1f).fillMaxWidth())
            shown.isEmpty() -> CutEmpty(stringResource(R.string.ac_media_empty), Modifier.weight(1f))
            else -> LazyVerticalGrid(GridCells.Adaptive(92.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.media.grid"), contentPadding = PaddingValues(2.dp), horizontalArrangement = Arrangement.spacedBy(2.dp), verticalArrangement = Arrangement.spacedBy(2.dp)) {
                items(shown, key = { it.uri.toString() }) { item ->
                    val order = chosen.indexOf(item.uri)
                    val label = item.name + if (item.video) " " + mediaDuration(item.durationMs) else ""
                    Box(Modifier.aspectRatio(1f).semantics { contentDescription = label; selected = order >= 0 }.testTag("cut.media.item").tocavel(shrink = 1f) {
                        if (single) use(listOf(item.uri)) else if (order >= 0) chosen.removeAt(order) else chosen.add(item.uri)
                    }) {
                        MediaThumb(item.uri, item.video, Modifier.fillMaxSize())
                        if (order >= 0) Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = .35f)).border(2.dp, AureaColors.Accent))
                        if (item.video) Text(mediaDuration(item.durationMs), style = AureaType.of(11f, FontWeight.W600, color = Color.White), modifier = Modifier.align(Alignment.BottomEnd).padding(4.dp).clip(RoundedCornerShape(4.dp)).background(Color.Black.copy(alpha = .5f)).padding(horizontal = 4.dp))
                        // A ordem do toque é a ordem em que os clipes entram.
                        if (!single) Box(Modifier.align(Alignment.TopEnd).padding(5.dp).size(22.dp).clip(CircleShape).background(if (order >= 0) AureaColors.Accent else Color.Black.copy(alpha = .3f)).border(1.5.dp, Color.White, CircleShape), contentAlignment = Alignment.Center) {
                            if (order >= 0) Text("${order + 1}", style = AureaType.of(11f, FontWeight.W700, color = AureaColors.OnAccent))
                        }
                    }
                }
            }
        }
        if (open && !single) Box(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 8.dp)) {
            CutButton(if (chosen.isEmpty()) stringResource(R.string.ac_add) else stringResource(R.string.ac_add_count, chosen.size), "cut.media.add", Modifier.fillMaxWidth(), enabled = chosen.isNotEmpty()) { use(chosen.toList()) }
        }
    }
}

// --- Som ------------------------------------------------------------------------------------

@Composable
internal fun CutAudioPanel(store: EditorStore, state: CutState, done: () -> Unit) {
    val context = LocalContext.current
    var query by rememberSaveable { mutableStateOf("") }
    val list by produceState<List<AudioEntry>?>(null) { value = withContext(Dispatchers.IO) { OmegaAudioLibrary.load(context) } }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) { OmegaAudioPreview.stop(); store.importAudio(uri); state.closeAll() }
    }
    val failed = stringResource(R.string.ac_audio_cant_play)
    DisposableEffect(Unit) { onDispose { OmegaAudioPreview.stop() } }
    val wanted = com.aurea.aurea.editor.panels.normalizeSearch(query.trim())
    val shown = list.orEmpty().filter { wanted.isEmpty() || com.aurea.aurea.editor.panels.normalizeSearch("${it.title} ${it.artist} ${it.album}").contains(wanted) }
    CutPanelFrame(stringResource(R.string.ac_tool_audio), "audio", done) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            CutButton(stringResource(R.string.ac_audio_files), "cut.audio.files", Modifier.weight(1f), strong = false, icon = CutIcon.Folder) { pick.launch(arrayOf("audio/*", "application/ogg", "video/*")) }
            CutButton(stringResource(R.string.ac_record_voice), "cut.audio.record", Modifier.weight(1f), strong = false, icon = CutIcon.Record) { OmegaAudioPreview.stop(); state.open(CutPanel.Voice) }
        }
        if (list.orEmpty().size > 8) CutSearch(query, stringResource(R.string.ac_search_audio), "cut.audio.search") { query = it }
        if (list != null && shown.isEmpty()) CutEmpty(stringResource(if (wanted.isEmpty()) R.string.ac_audio_empty else R.string.ac_nothing_found), Modifier.weight(1f))
        else LazyColumn(Modifier.weight(1f).fillMaxWidth().testTag("cut.audio.list"), contentPadding = PaddingValues(horizontal = 14.dp, vertical = 4.dp)) {
            items(shown, key = { it.source }) { e ->
                val playing = OmegaAudioPreview.playing == e.source
                Row(Modifier.fillMaxWidth().heightIn(min = 54.dp), verticalAlignment = Alignment.CenterVertically) {
                    CutIconButton(if (playing) CutIcon.Pause else CutIcon.Play, stringResource(if (playing) R.string.ac_pause else R.string.ac_audio_listen, e.title), "cut.audio.play") { store.pause(); OmegaAudioPreview.toggle(context, e.source) { store.showToast(failed) } }
                    Column(Modifier.weight(1f).padding(horizontal = 6.dp)) {
                        Text(e.title, style = AureaType.of(14f), maxLines = 1, overflow = TextOverflow.Ellipsis)
                        Text(listOf(e.artist, mediaDuration(e.durationMs)).filter { it.isNotBlank() }.joinToString(" · "), style = AureaType.of(12f, color = AureaColors.Muted), maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                    CutButton(stringResource(R.string.ac_add), "cut.audio.add") { OmegaAudioPreview.stop(); store.importAudioSource(e.source, e.title); state.closeAll() }
                }
            }
        }
    }
}

/** Gravar narração por cima do vídeo: ele toca mudo enquanto a pessoa fala. */
@Composable
internal fun CutVoicePanel(store: EditorStore, done: () -> Unit) {
    val context = LocalContext.current
    var recorder by remember { mutableStateOf<VoiceTakeRecorder?>(null) }
    var start by remember { mutableIntStateOf(0) }
    var began by remember { mutableLongStateOf(0L) }
    var seconds by remember { mutableFloatStateOf(0f) }
    val levels = remember { mutableStateListOf<Float>() }
    val denied = stringResource(R.string.ac_voice_denied)
    val broken = stringResource(R.string.ac_voice_failed)
    fun finish(keep: Boolean) {
        val r = recorder ?: return
        recorder = null
        store.pause()
        if (keep && r.stop()) store.importVoiceRecording(r.file, start) else if (!keep) r.discard()
    }
    fun begin() {
        store.pause()
        start = store.playhead
        val r = VoiceTakeRecorder(context, store.newVoiceRecordingFile()) { finish(true) }
        if (!r.start()) { store.showToast(broken); return }
        levels.clear(); seconds = 0f; began = System.nanoTime(); recorder = r
        if (store.layers.any { it.endFrame > start }) store.play()
    }
    val ask = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok -> if (ok) begin() else store.showToast(denied) }
    LaunchedEffect(recorder) {
        val r = recorder ?: return@LaunchedEffect
        while (true) {
            delay(60)
            seconds = (System.nanoTime() - began) / 1e9f
            levels.add((r.amplitude() / 14000f).coerceIn(.03f, 1f))
            if (levels.size > 120) levels.removeAt(0)
        }
    }
    DisposableEffect(Unit) { onDispose { recorder?.let { r -> recorder = null; if (r.stop()) store.importVoiceRecording(r.file, start) } } }
    val recording = recorder != null
    CutPanelFrame(stringResource(R.string.ac_record_voice), "voice", { finish(true); done() }) {
        Column(Modifier.weight(1f).fillMaxWidth().padding(16.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.SpaceEvenly) {
            Canvas(Modifier.fillMaxWidth().height(56.dp)) {
                val step = 4.dp.toPx()
                levels.forEachIndexed { i, v -> val x = size.width - (levels.size - i) * step; if (x >= 0) drawRoundRect(AureaColors.Accent, Offset(x, size.height / 2 * (1 - v)), Size(step * .6f, size.height * v), CornerRadius(step)) }
            }
            Text("%d:%04.1f".format(java.util.Locale.ROOT, (seconds / 60).toInt(), seconds % 60), style = AureaType.of(22f, FontWeight.W600))
            val label = stringResource(if (recording) R.string.ac_voice_stop else R.string.ac_voice_start)
            Box(Modifier.size(70.dp).semantics { contentDescription = label }.testTag("cut.voice.toggle").tocavel {
                if (recording) { finish(true); done() }
                else if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) begin() else ask.launch(Manifest.permission.RECORD_AUDIO)
            }.border(3.dp, Color.White, CircleShape), contentAlignment = Alignment.Center) {
                Box(Modifier.size(if (recording) 28.dp else 54.dp).clip(if (recording) RoundedCornerShape(7.dp) else CircleShape).background(AureaColors.Danger))
            }
            CutNote(stringResource(R.string.ac_voice_hint))
        }
    }
}

// --- Figurinhas: formas e emoji -----------------------------------------------------------------

private val stickerShapes = listOf(26 to R.string.sh_shape_heart, 11 to R.string.editor_estrela, 0 to R.string.sh_shape_circle, 10 to R.string.sh_shape_square, 1 to R.string.sh_shape_rounded, 12 to R.string.sh_shape_capsule,
    29 to R.string.sh_shape_bubble, 8 to R.string.sh_shape_arrow, 22 to R.string.sh_shape_double_arrow, 30 to R.string.sh_shape_bolt, 23 to R.string.sh_shape_burst, 27 to R.string.sh_shape_seal, 24 to R.string.sh_shape_line,
    3 to R.string.sh_shape_ring, 4 to R.string.sh_shape_triangle, 25 to R.string.sh_shape_diamond, 16 to R.string.sh_shape_pentagon, 6 to R.string.editor_poligono, 15 to R.string.sh_shape_octagon, 19 to R.string.sh_shape_star4,
    20 to R.string.sh_shape_star6, 7 to R.string.sh_shape_flower, 2 to R.string.sh_shape_cross, 21 to R.string.sh_shape_gear, 28 to R.string.sh_shape_arc, 31 to R.string.sh_shape_wave, 32 to R.string.sh_shape_blob, 33 to R.string.sh_shape_moon, 34 to R.string.sh_shape_teardrop)

private val emoji = ("😂 ❤️ 🔥 😍 😭 😎 🥰 🤣 😱 🤯 😅 🙏 👏 👍 👎 👀 💀 🤔 🙄 😴 🥳 😡 😢 😘 🤩 😏 🤡 👻 💯 ✨ ⭐ ⚡ 💥 💫 🎉 🎶 🎵 🎬 📸 🎮 ⚽ 🏀 🏆 🥇 🚀 ✈️ 🚗 🏠 🌍 🌙 ☀️ 🌈 ☁️ ❄️ 🌊 🌹 🌸 🍀 🍕 🍔 🍿 🍺 ☕ 🎂 💰 💸 💎 👑 🎁 📱 💻 ⏰ ✅ ❌ ❗ ❓ ➡️ ⬅️ ⬆️ ⬇️ 💙 💚 💛 🧡 💜 🖤 🤍 💔 👉 👈 👇 👆 ✌️ 🤞 🤝 💪 🫶 🙌 🐶 🐱 🦁 🐸 🦋").split(' ')

@Composable
internal fun CutStickerPanel(store: EditorStore, state: CutState, done: () -> Unit) {
    var tab by rememberSaveable { mutableIntStateOf(0) }
    CutPanelFrame(stringResource(R.string.ac_tool_stickers), "stickers", done, leading = { CutHeadAction(stringResource(R.string.ac_image), "cut.sticker.image") { state.open(CutPanel.Media(overlay = true)) } }) {
        CutTabs(listOf(stringResource(R.string.ac_emoji), stringResource(R.string.ac_shapes)), tab, "cut.sticker.tab") { tab = it }
        LazyVerticalGrid(GridCells.Adaptive(if (tab == 0) 52.dp else 72.dp), Modifier.weight(1f).fillMaxWidth().testTag("cut.sticker.grid"), contentPadding = PaddingValues(12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            if (tab == 0) items(emoji, key = { it }) { e ->
                Box(Modifier.size(52.dp).clip(RoundedCornerShape(12.dp)).testTag("cut.emoji").tocavel {
                    store.cutSticker(e)
                    state.closeAll()
                }, contentAlignment = Alignment.Center) { Text(e, fontSize = 30.sp) }
            } else items(stickerShapes, key = { it.first }) { (preset, name) ->
                CutTile(stringResource(name), false, "cut.shape.$preset", onClick = {
                    store.cutCreate { val before = store.layers.size; store.addShape(preset); if (store.layers.size > before) store.primary ?: -1L else -1L }
                    state.closeAll()
                }) { Canvas(Modifier.size(38.dp)) { drawShapePreset(preset, AureaColors.Text) } }
            }
        }
    }
}

// --- Legendas ------------------------------------------------------------------------------------

@Composable
internal fun CutCaptionsPanel(store: EditorStore, board: CutBoard, done: () -> Unit) {
    val cap = store.captions
    // De onde vem a fala: o clipe escolhido, o da trilha principal ou o primeiro som.
    val source = remember(store.primary, store.layers) {
        val chosen = board.find(store.primary)
        when {
            chosen != null && cap.isCaption(chosen.id) -> chosen.id
            chosen?.row?.hasSound == true -> chosen.id
            else -> board.mainAt(store.playhead)?.takeIf { it.row?.hasSound == true }?.id ?: board.main?.clips?.firstOrNull { it.row?.hasSound == true }?.id
                ?: board.lanes.flatMap { it.clips }.firstOrNull { it.row?.hasSound == true }?.id
        }
    }
    LaunchedEffect(source) { source?.let(cap::open) }
    var languages by rememberSaveable { mutableStateOf(false) }
    val srt = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { it?.let(cap::importSrt) }
    val auto = stringResource(R.string.ac_language_auto)
    CutPanelFrame(stringResource(R.string.ac_tool_captions), "captions", done, leading = {
        if (cap.captionCount > 0) CutHeadAction(stringResource(R.string.ac_remove), "cut.captions.remove") { cap.removeAll() }
    }) {
        CutPanelBody {
            if (source == null) { CutNote(stringResource(R.string.ac_captions_no_sound)); return@CutPanelBody }
            val busy = cap.busy
            if (busy != null) {
                CutNote(busy)
                CutButton(stringResource(R.string.ac_cancel), "cut.captions.cancel", Modifier.fillMaxWidth(), strong = false) { cap.cancelTranscription() }
            } else {
                CutActionRow(CutIcon.Voice, stringResource(R.string.ac_language), "cut.captions.language", trailing = { Text(cap.speechLanguage?.let(SpeechLanguages::endonym) ?: auto, style = AureaType.of(13f, color = AureaColors.Accent)) }) { languages = true }
                Row(Modifier.fillMaxWidth().padding(vertical = 6.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    CutButton(stringResource(if (cap.captionCount > 0) R.string.ac_captions_again else R.string.ac_captions_make), "cut.captions.make", Modifier.weight(1.4f), icon = CutIcon.Captions) { store.pause(); cap.transcribe() }
                    CutButton("SRT", "cut.captions.srt", Modifier.weight(.6f), strong = false, icon = CutIcon.Folder) { srt.launch(arrayOf("*/*")) }
                }
            }
            cap.error?.let { CutNote(it, danger = true) }
            cap.notice?.let { CutNote(it) }
            CutSection(stringResource(R.string.ac_captions_style))
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                cap.templates.forEach { t ->
                    CutTile(captionTemplateName(t), cap.templateId == t.id, "cut.captions.${t.id}", Modifier.width(96.dp), onClick = { cap.applyTemplate(t.id) }) { CaptionSample(t.preview, "Aurea Cut", 15.sp) }
                }
            }
            val s = cap.settings
            CutSlider(stringResource(R.string.ac_size), s.sizeFrac * 1000f, 20f..160f, "cut.captions.size", default = 65f) { v -> cap.update { it.copy(sizeFrac = v / 1000f) } }
            CutSlider(stringResource(R.string.ac_position_y), s.posY * 100f, 5f..95f, "cut.captions.y", default = 78f, format = { "${it.roundToInt()}%" }) { v -> cap.update { it.copy(posY = v / 100f) } }
            CutSlider(stringResource(R.string.ac_captions_words), s.maxWords.toFloat(), 1f..12f, "cut.captions.words", default = 4f) { v -> cap.update { it.copy(maxWords = v.roundToInt()) } }
            CutSwitchRow(stringResource(R.string.ac_captions_highlight), s.highlight, "cut.captions.highlight") { on -> cap.update { it.copy(highlight = on) } }
            CutSwitchRow(stringResource(R.string.ac_captions_upper), s.uppercase, "cut.captions.upper") { on -> cap.update { it.copy(uppercase = on) } }
        }
    }
    if (languages) CutDialog(stringResource(R.string.ac_language), { languages = false }) {
        LazyColumn(Modifier.fillMaxWidth().height(320.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            items(listOf<String?>(null) + SpeechLanguages.codes, key = { it ?: "auto" }) { code ->
                val on = cap.speechLanguage == code
                Box(Modifier.fillMaxWidth().heightIn(min = 44.dp).clip(RoundedCornerShape(10.dp)).background(if (on) AureaColors.AccentDim else AureaColors.Chip).testTag("cut.language.${code ?: "auto"}").cutChoice(on) { cap.chooseLanguage(code); languages = false }.padding(horizontal = 12.dp), contentAlignment = Alignment.CenterStart) {
                    Text(code?.let(SpeechLanguages::endonym) ?: auto, style = AureaType.of(14f, color = if (on) AureaColors.Accent else AureaColors.Text))
                }
            }
        }
    }
}

// --- Formato, fundo e projeto -----------------------------------------------------------------------

private val ratios = listOf(9 to 16, 16 to 9, 1 to 1, 4 to 5, 3 to 4, 4 to 3, 2 to 1, 21 to 9)

@Composable
internal fun CutRatioPanel(store: EditorStore, done: () -> Unit) {
    val c = store.composition ?: return
    val short = minOf(c.width, c.height)
    CutPanelFrame(stringResource(R.string.ac_tool_ratio), "ratio", done) {
        CutPanelBody {
            Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(vertical = 10.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                ratios.forEach { (a, b) ->
                    val w = if (a >= b) evenSide(short.toDouble() * a / b) else evenSide(short.toDouble())
                    val h = if (a >= b) evenSide(short.toDouble()) else evenSide(short.toDouble() * b / a)
                    val on = abs(c.width.toFloat() / c.height - a.toFloat() / b) < .01f
                    CutTile("$a:$b", on, "cut.ratio.$a.$b", Modifier.width(66.dp), onClick = { if (!on && c.fits(w, h)) { store.pause(); store.setCompositionSize(w, h) } }) {
                        val k = 38f / maxOf(a, b)
                        Box(Modifier.size((a * k).dp, (b * k).dp).border(2.dp, if (on) AureaColors.Accent else AureaColors.Text, RoundedCornerShape(3.dp)))
                    }
                }
            }
            CutNote(stringResource(R.string.ac_ratio_hint))
        }
    }
}

@Composable
internal fun CutBackgroundPanel(store: EditorStore, board: CutBoard, state: CutState, done: () -> Unit) {
    val c = store.composition ?: return
    CutPanelFrame(stringResource(R.string.ac_tool_background), "background", done) {
        CutPanelBody {
            CutColorRow(stringResource(R.string.ac_color), c.background.toFloatArray(), "cut.background.color") { store.setCompositionBackground(it[0], it[1], it[2], 1f) }
            val blurName = stringResource(R.string.ac_background_blur)
            // Fundo desfocado: o próprio clipe, ampliado e borrado, atrás do vídeo.
            val clip = board.mainAt(store.playhead)
            CutSection(stringResource(R.string.ac_background_blur))
            CutButton(stringResource(R.string.ac_background_blur_make), "cut.background.blur", Modifier.fillMaxWidth(), strong = false, enabled = clip != null, icon = CutIcon.Blur) {
                if (clip != null && store.cutBlurBackground(clip.id, blurName)) state.closeAll()
            }
            CutNote(stringResource(R.string.ac_background_blur_hint))
        }
    }
}

private val rates = doubleArrayOf(24.0, 25.0, 30.0, 50.0, 60.0)
/** Os codificadores de vídeo só aceitam lados pares. */
private fun evenSide(side: Double): Int = (side / 2).roundToInt() * 2

private val sizes = intArrayOf(480, 720, 1080, 1440, 2160)

@Composable
internal fun CutProjectPanel(store: EditorStore, state: CutState, done: () -> Unit) {
    val c = store.composition ?: return
    var title by rememberSaveable { mutableStateOf(store.project.title) }
    val short = minOf(c.width, c.height)
    val name = stringResource(R.string.ac_project_name)
    CutPanelFrame(stringResource(R.string.ac_project), "project", { title.trim().takeIf { it.isNotEmpty() && it != store.project.title }?.let(store::renameProject); done() }) {
        CutPanelBody {
            CutSection(name)
            BasicTextField(title, { title = it.take(80) }, singleLine = true, textStyle = AureaType.of(15f), cursorBrush = SolidColor(AureaColors.Accent),
                modifier = Modifier.fillMaxWidth().clip(RoundedCornerShape(10.dp)).background(AureaColors.Chip).padding(12.dp).semantics { contentDescription = name }.testTag("cut.project.title"))
            CutSection(stringResource(R.string.ac_resolution))
            val fit = sizes.filter { s -> c.fits((c.width.toLong() * s / short).toInt(), (c.height.toLong() * s / short).toInt()) }
            CutChips(fit.map { if (it == 2160) "4K" else "${it}p" }, fit.indexOf(short), "cut.project.size") { i ->
                val s = fit[i]
                store.setCompositionSize(evenSide(c.width.toDouble() * s / short), evenSide(c.height.toDouble() * s / short))
            }
            CutSection(stringResource(R.string.ac_frame_rate))
            CutChips(rates.map { "${it.roundToInt()} fps" }, rates.indexOfFirst { abs(it - c.fps) < .05 }, "cut.project.fps") { store.setCompositionFps(rates[it]) }
            CutActionRow(CutIcon.Ratio, stringResource(R.string.ac_tool_ratio), "cut.project.ratio") { state.push(CutPanel.Ratio) }
            CutSection(stringResource(R.string.ac_timeline))
            CutSwitchRow(stringResource(R.string.ac_snapping), store.snapping, "cut.project.snap", stringResource(R.string.ac_snapping_hint)) { store.snapping = it }
            CutSwitchRow(stringResource(R.string.ac_follow), store.cutFollow, "cut.project.follow", stringResource(R.string.ac_follow_hint)) { store.changeCutFollow(it) }
            CutSection(stringResource(R.string.ac_interface))
            CutChips(listOf(stringResource(R.string.ui_mode_composition), stringResource(R.string.ac_mode_name), stringResource(R.string.ui_mode_edit)), 1, "cut.project.mode") {
                if (it != 1) { state.closeAll(); store.setUiMode(if (it == 0) com.aurea.aurea.state.UI_MODE_COMPOSITION else com.aurea.aurea.state.UI_MODE_EDIT) }
            }
        }
    }
}
