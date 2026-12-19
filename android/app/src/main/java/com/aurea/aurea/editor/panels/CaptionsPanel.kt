package com.aurea.aurea.editor.panels

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.captions.CaptionSettings
import com.aurea.aurea.captions.CaptionsState
import com.aurea.aurea.captions.SpeechLanguages
import com.aurea.aurea.captions.WhisperQuality
import com.aurea.aurea.ui.ds.AureaToggle
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.util.Locale

@Composable
internal fun CaptionsPanel(env: PanelEnv) {
    val store = env.store
    val cap = store.captions
    val sourceLayers = store.editingLayers.filter { it.kind == 1 || it.kind == 3 }
    val selectedCaption = store.captionTracks.any { it.layer == store.primary }
    if (store.primary == null || (store.detail?.kind != 1 && store.detail?.kind != 3 && !selectedCaption)) {
        if (com.aurea.aurea.editor.amFlowOn) { CaptionPickLayerAm(env, sourceLayers); return }
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            item { CapNote(stringResource(R.string.sh_add_captions_need_speech), AureaColors.Muted) }
            val tracks = store.captionTracks.mapTo(HashSet()) { it.layer }
            (store.editingLayers.filter { it.id in tracks } + sourceLayers).forEach { layer ->
                item(key = layer.id) { CapAction(layer.name) { store.select(layer.id) } }
            }
        }
        return
    }
    val layerId = store.primary ?: return
    LaunchedEffect(layerId, store.curveRevision) { cap.open(layerId) }
    // Fluxo novo: a moldura e os parâmetros do Alight Motion (o Aurea PC e a Edição seguem com esta).
    if (com.aurea.aurea.editor.amFlowOn) { CaptionAmPanel(env, layerId); return }
    var tab by androidx.compose.runtime.saveable.rememberSaveable(layerId) {
        androidx.compose.runtime.mutableIntStateOf(0)
    }
    var transcript by remember(layerId) { mutableStateOf(false) }
    var presetsOnBlocks by remember(layerId) { mutableStateOf(false) }
    val tabs = listOf(
        PanelIconTab(CupertinoGlyph.CaptionsBubble, stringResource(R.string.fn_cap_tab_list), "captions.tab.list"),
        PanelIconTab(CupertinoGlyph.Paintbrush, stringResource(R.string.tx_tab_style), "captions.tab.style"),
        PanelIconTab(CupertinoGlyph.Gear, stringResource(R.string.caption_star_setup), "captions.tab.setup"),
        PanelIconTab(CupertinoGlyph.Sparkles, stringResource(R.string.home_presets_short), "captions.tab.presets"),
    )
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            tabs.forEachIndexed { index, item ->
                val on = tab == index
                val tint = if (on) AureaColors.Accent else AureaColors.Muted
                Column(Modifier.weight(1f).height(48.dp).clip(RoundedCornerShape(10.dp))
                    .background(if (on) AureaColors.AccentDim else AureaColors.Chip)
                    .testTag(item.tag).tocavel(role = Role.Tab) { tab = index }
                    .semantics { selected = on; contentDescription = item.label },
                    verticalArrangement = Arrangement.Center, horizontalAlignment = Alignment.CenterHorizontally) {
                    CupertinoIcon(item.glyph, 17.dp, tint)
                    Text(item.label, style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, color = tint)), maxLines = 1)
                }
            }
        }
        Box(Modifier.weight(1f).fillMaxWidth()) {
            when (tab) {
                0 -> Column {
                    if (cap.words.isNotEmpty()) {
                        Box(Modifier.padding(horizontal = 14.dp)) {
                            CapChips(listOf(stringResource(R.string.fn_cap_tab_list), stringResource(R.string.fn_cap_tab_transcript)),
                                if (transcript) 1 else 0) { transcript = it == 1 }
                        }
                    }
                    Box(Modifier.weight(1f)) {
                        when {
                            transcript && cap.words.isNotEmpty() -> CaptionTranscriptTab(cap, store)
                            cap.track != null -> CaptionListTab(cap, store, onOwnStyle = { tab = 1 }, onConverted = env.onClose)
                            else -> CaptionPrepareTab(cap)
                        }
                    }
                }
                1 -> CaptionStyleTab(cap, store, onSaved = { tab = 3 })
                2 -> CaptionCreateTab(cap)
                else -> LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(14.dp),
                    verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    item { CaptionJobStatus(cap) }
                    item {
                        val chosen = cap.selectedBlocks
                        if (chosen.isNotEmpty()) {
                            CapChips(listOf(stringResource(R.string.cap053_scope_track), stringResource(R.string.cap053_scope_selected, chosen.size)),
                                if (presetsOnBlocks) 1 else 0) { presetsOnBlocks = it == 1 }
                        }
                        val target = remember(presetsOnBlocks, chosen, cap.track) {
                            if (presetsOnBlocks && chosen.isNotEmpty() && cap.track != null) cap.blockLook(chosen) else cap
                        }
                        CaptionTemplateRow(target)
                    }
                    item { CaptionPresetBrowser(cap) }
                }
            }
        }
    }
}

@Composable
private fun CaptionPrepareTab(cap: CaptionsState) {
    val srt = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> uri?.let { cap.importSrt(it) } }
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        item { CaptionJobStatus(cap) }
        item { CapNote(stringResource(R.string.cap053_no_captions), AureaColors.Muted) }
        item {
            CapAction(stringResource(R.string.panel_gerar_legendas), primary = true, enabled = cap.lookEnabled) {
                if (cap.words.isNotEmpty()) cap.generate() else cap.transcribe(cap.speechLanguage)
            }
        }
        item {
            CapAction(stringResource(R.string.cap053_import), enabled = cap.lookEnabled) {
                srt.launch(arrayOf("application/x-subrip", "text/vtt", "text/*", "application/octet-stream"))
            }
        }
    }
}

/** Estado do trabalho (andamento, erro, aviso, cancelar): o mesmo em todas as abas. */
@Composable
internal fun CaptionJobStatus(cap: CaptionsState) {
    Column {
        cap.busy?.let {
            CapNote(it, AureaColors.Accent)
            CapAction(stringResource(R.string.common_cancel)) { cap.cancelTranscription() }
        }
        cap.error?.let { CapNote(it, AureaColors.Danger) }
        cap.notice?.let { CapNote(it, AureaColors.Muted) }
    }
}

/**
 * Configuração de transcrição e das opções usadas para criar ou refazer a faixa.
 */
@Composable
private fun CaptionCreateTab(cap: CaptionsState) {
    val s = cap.settings
    val idle = cap.busy == null
    var translateEnglish by remember { mutableStateOf(false) }
    val srt = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> uri?.let { cap.importSrt(it) } }
    fun set(f: (CaptionSettings) -> CaptionSettings) = cap.update(custom = false, f = f)
    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(horizontal = 18.dp, vertical = 10.dp)) {
        item(key = "status") { CaptionJobStatus(cap) }
        item(key = "transcrever") {
            Column {
                CapSection(stringResource(R.string.cap053_transcribe_title))
                CaptionSpeechLanguagePicker(cap.speechLanguage, idle, onPick = cap::chooseLanguage)
                CapToggle(stringResource(R.string.beta_translate_english), translateEnglish) { translateEnglish = it }
                Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    CapAction(
                        if (cap.words.isNotEmpty()) stringResource(R.string.panel_transcrever_novo) else stringResource(R.string.panel_gerar_legendas),
                        primary = cap.words.isEmpty(), enabled = idle,
                    ) { cap.transcribe(cap.speechLanguage, translateEnglish = translateEnglish) }
                    CapAction(stringResource(R.string.cap053_import), enabled = idle) {
                        srt.launch(arrayOf("application/x-subrip", "text/vtt", "text/*", "application/octet-stream"))
                    }
                }
                CapLabel(stringResource(R.string.cap041_offline_model))
                SpeechControls(cap)
            }
        }
        item(key = "criar") {
            Column {
                CapSection(stringResource(R.string.cap053_create_title))
                if (s.mode == 0) {
                    CapLabel(stringResource(R.string.pn_caption_lines))
                    CapChips(listOf("1", "2"), s.maxLines - 1) { i -> set { it.copy(maxLines = i + 1) } }
                    CapLabel(stringResource(R.string.pn_caption_chars_per_line))
                    val chars = listOf(12, 18, 24, 32, 42)
                    CapChips(chars.map { "$it" }, chars.indexOf(s.maxChars)) { i -> set { it.copy(maxChars = chars[i]) } }
                }
                CapLabel(stringResource(R.string.cap053_min_duration))
                val mins = listOf(0.5f, 0.8f, 1.2f, 2f)
                CapChips(mins.map { stringResource(R.string.cap053_seconds, com.aurea.aurea.ui.ds.numeroPtBr(it, 1)) },
                    mins.indexOfFirst { kotlin.math.abs(it - s.minDurationSec) < 0.01f }) { i -> set { it.copy(minDurationSec = mins[i]) } }
                CapLabel(stringResource(R.string.cap053_gap))
                val gaps = listOf(0, 2, 4, 8)
                CapChips(gaps.map { "$it" }, gaps.indexOf(s.gapFrames)) { i -> set { it.copy(gapFrames = gaps[i]) } }
                CapToggle(stringResource(R.string.cap053_break_sentence), s.breakOnSentence) { v -> set { it.copy(breakOnSentence = v) } }
                CapToggle(stringResource(R.string.pn_caption_break_pauses), s.breakOnPause) { v -> set { it.copy(breakOnPause = v) } }
                CapToggle(stringResource(R.string.pn_caption_remove_fillers), s.removeFillers) { v -> set { it.copy(removeFillers = v) } }
                CapNote(stringResource(R.string.cap053_create_note), AureaColors.Muted)
                Row(Modifier.fillMaxWidth().padding(vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (cap.captionCount == 0) {
                        CapAction(stringResource(R.string.pn_caption_create), primary = true, enabled = cap.words.isNotEmpty() && idle) { cap.generate() }
                    } else {
                        CapAction(stringResource(R.string.pn_caption_redo), primary = true, enabled = cap.words.isNotEmpty() && idle) { cap.generate() }
                        CapAction(stringResource(R.string.pn_caption_remove_n, cap.captionCount), enabled = idle) { cap.removeAll() }
                    }
                }
            }
        }
        item(key = "fim") { Spacer(Modifier.height(24.dp)) }
    }
}

@Composable
internal fun CaptionSpeechLanguagePicker(
    language: String?,
    enabled: Boolean,
    modifier: Modifier = Modifier,
    label: String = stringResource(R.string.panel_idioma_fala),
    onPick: (String?) -> Unit,
) {
    val context = LocalContext.current
    val locale = AppText.resources(context).configuration.locales[0] ?: Locale.getDefault()
    val focusManager = LocalFocusManager.current
    val auto = stringResource(R.string.cap025_lang_auto)
    val name = language?.let(SpeechLanguages::endonym) ?: auto
    var expanded by remember { mutableStateOf(false) }
    var query by remember { mutableStateOf("") }
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    Column(modifier.fillMaxWidth().padding(horizontal = if (am) 11.dp else 0.dp)) {
        Row(Modifier.fillMaxWidth().heightIn(min = 44.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(label, Modifier.weight(1f), style = AureaType.BodySmall)
            val current = language?.let { SpeechLanguages.spoken(locale, it) } ?: auto
            CapChip("$name  ▾", on = expanded, enabled = enabled, description = "$label. $current") {
                if (expanded) focusManager.clearFocus()
                query = ""
                expanded = !expanded
            }
        }
        if (expanded && enabled) {
            if (am) CapTextField(query, stringResource(R.string.common_search)) { query = it }
            else OutlinedTextField(
                value = query,
                onValueChange = { query = it },
                label = { Text(stringResource(R.string.common_search)) },
                singleLine = true,
                modifier = Modifier.fillMaxWidth(),
            )
            val spoken = remember(locale) { SpeechLanguages.codes.associateWith { SpeechLanguages.spoken(locale, it) } }
            val codes = remember(query, spoken, auto) {
                val search = SpeechLanguages.searchKey(query)
                (listOf<String?>(null) + SpeechLanguages.codes).filter { code ->
                    search.isEmpty() || (code ?: "auto") == search ||
                        SpeechLanguages.searchKey(code?.let { spoken[it] } ?: auto).contains(search)
                }
            }
            LazyColumn(
                Modifier.fillMaxWidth().heightIn(max = 232.dp),
                contentPadding = PaddingValues(vertical = 6.dp),
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                items(codes, key = { it ?: "auto" }) { code ->
                    val selected = language == code
                    Row(Modifier.fillMaxWidth().heightIn(min = 44.dp).clip(RoundedCornerShape(if (am) 5.dp else 8.dp))
                        .background(if (am) (if (selected) AureaColors.FxSegmentPick else AureaColors.FxLowSurface) else if (selected) AureaColors.AccentDim else AureaColors.Chip)
                        .tocavel(role = Role.RadioButton) {
                            onPick(code)
                            expanded = false
                            focusManager.clearFocus()
                        }
                        .semantics {
                            this.selected = selected
                            contentDescription = code?.let { spoken[it] } ?: auto
                        }
                        .padding(horizontal = 10.dp), verticalAlignment = Alignment.CenterVertically) {
                        Text(code?.let(SpeechLanguages::endonym) ?: auto, style = AureaType.BodySmall,
                            color = if (selected) AureaColors.Accent else AureaColors.Text)
                    }
                }
            }
        }
    }
}

/** O modelo do aparelho (usado sem internet ou sem conta): qualidade e download. */
@Composable
private fun SpeechControls(cap: CaptionsState) {
    val idle = cap.busy == null
    CapLabel(stringResource(R.string.cap025_quality))
    // Memória e arquivo baixado mudam entre uma transcrição e outra, não a cada quadro.
    val fits = remember(cap.busy) { WhisperQuality.entries.map { cap.qualityFits(it) } }
    val ready = remember(cap.busy) { WhisperQuality.entries.map { cap.qualityDownloaded(it) } }
    val unavailable = stringResource(R.string.cap025_quality_unavailable)
    val labels = WhisperQuality.entries.map { stringResource(it.label) }
    val hints = WhisperQuality.entries.map { stringResource(it.hint) }
    CapChips(
        options = labels,
        selected = cap.quality.ordinal,
        descriptions = WhisperQuality.entries.map { q ->
            labels[q.ordinal] + ". " + hints[q.ordinal] + (if (fits[q.ordinal]) "" else " " + unavailable)
        },
        enabled = { idle && fits[it] },
    ) { cap.chooseQuality(WhisperQuality.entries[it]) }
    val q = cap.quality
    CapNote(hints[q.ordinal], AureaColors.Muted)
    when {
        !fits[q.ordinal] -> CapNote(unavailable, AureaColors.Danger)
        ready[q.ordinal] -> CapNote(stringResource(R.string.cap025_quality_ready), AureaColors.Muted)
        else -> CapNote(stringResource(R.string.cap025_quality_needs_download, q.megabytes), AureaColors.Muted)
    }
}

// ---- peças comuns das abas de legenda (cara do AUREA) ----

@Composable
internal fun CapNote(text: String, color: androidx.compose.ui.graphics.Color) {
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    Text(text, modifier = Modifier.padding(horizontal = if (am) 5.dp else 0.dp, vertical = 6.dp),
        style = AureaType.Base.merge(TextStyle(fontSize = if (am) 12.5.sp else 13.sp, color = color)))
}

@Composable
internal fun CapLabel(text: String) {
    Spacer(Modifier.height(8.dp))
    Text(text, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W700, color = AureaColors.Muted)))
}

/** Título de seção da aba (um degrau acima de [CapLabel]). */
@Composable
internal fun CapSection(text: String) {
    Spacer(Modifier.height(10.dp))
    Text(text, Modifier.semantics { this.heading() },
        style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, fontWeight = FontWeight.W700, color = AureaColors.Text)))
}

@Composable
internal fun CapChips(
    options: List<String>,
    selected: Int,
    descriptions: List<String>? = null,
    enabled: (Int) -> Boolean = { true },
    onPick: (Int) -> Unit,
) {
    Row(
        Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).height(44.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        options.forEachIndexed { i, o -> CapChip(o, i == selected, enabled(i), descriptions?.getOrNull(i)) { onPick(i) } }
    }
}

/** Como [CapChips], mas quebra em linhas: a lista de idiomas inteira à vista. */
/** Escolha única: o leitor de tela ouve o nome, "selecionado" e se está desligada. */
@Composable
internal fun CapChip(label: String, on: Boolean, enabled: Boolean = true, description: String? = null, onClick: () -> Unit) {
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    Box(
        Modifier.clip(RoundedCornerShape(if (am) 5.dp else 8.dp))
            .background(if (am) (if (on) AureaColors.FxSegmentPick else AureaColors.FxLowSurface)
                else if (on) AureaColors.AccentDim else if (enabled) AureaColors.Chip else AureaColors.Chip.copy(alpha = 0.4f))
            .tocavel(enabled = enabled, role = Role.RadioButton, onClick = { if (enabled) onClick() })
            .semantics {
                selected = on
                if (description != null) contentDescription = description
                if (!enabled) disabled()
            }
            .padding(horizontal = 10.dp, vertical = 6.dp),
    ) {
        Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp,
            color = if (on) AureaColors.Accent else if (enabled) AureaColors.Text else AureaColors.Muted)))
    }
}

@Composable
internal fun CapToggle(label: String, checked: Boolean, onChange: (Boolean) -> Unit) {
    if (com.aurea.aurea.ui.ds.LocalAmParams.current) { AmToggleRow(label, checked, onChange = onChange); return }
    Row(Modifier.fillMaxWidth().height(44.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(label, modifier = Modifier.weight(1f), style = AureaType.Base.merge(TextStyle(fontSize = 13.sp)))
        AureaToggle(checked = checked, onCheckedChange = onChange)
    }
}

@Composable
internal fun CapAction(label: String, primary: Boolean = false, enabled: Boolean = true, description: String? = null, onClick: () -> Unit) {
    val am = com.aurea.aurea.ui.ds.LocalAmParams.current
    Box(
        Modifier.clip(RoundedCornerShape(if (am) 5.dp else 10.dp))
            .background(if (am) (if (primary && enabled) AureaColors.FxSegmentPick else AureaColors.FxLowSurface)
                else if (!enabled) AureaColors.Chip.copy(alpha = 0.4f) else if (primary) AureaColors.AccentDim else AureaColors.Chip)
            .tocavel(enabled = enabled, role = Role.Button, onClick = { if (enabled) onClick() })
            .semantics {
                if (description != null) contentDescription = description
                if (!enabled) disabled()
            }
            .padding(horizontal = 14.dp, vertical = 10.dp),
    ) {
        Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = if (am) FontWeight.W500 else FontWeight.W600,
            color = if (!enabled) AureaColors.Muted else if (primary) AureaColors.Accent else AureaColors.Text)))
    }
}
