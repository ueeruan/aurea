package com.aurea.aurea.editor.panels

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.captions.CaptionLook
import com.aurea.aurea.captions.CaptionLookTarget
import com.aurea.aurea.captions.CaptionSettings
import com.aurea.aurea.captions.CaptionsState
import com.aurea.aurea.captions.WhisperQuality
import com.aurea.aurea.ui.ds.FxRow
import com.aurea.aurea.ui.ds.swatchColor
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.tocavel
import kotlin.math.roundToInt

// =============================================================================
// LEGENDAS NO JEITO DO ALIGHT MOTION (19/12/2026, pedido do dono: "refazer a UI do caption
// também e deixar com parâmetros e UI do AM"). Mesma moldura dos Efeitos e do 3D: ‹ no
// trilho, abas em ícones à direita, cartões que recolhem e réguas no lugar das fichas
// "fino · médio · grosso". Só o fluxo novo ([LocalAmParams]); o Aurea PC e a Edição
// continuam com [CaptionsPanel] de antes. Par do iOS: CaptionAmPanel.swift.
// =============================================================================

/** As quatro abas, com as mesmas testTags de antes. */
@Composable
internal fun CaptionAmPanel(env: PanelEnv, layerId: Long) {
    val store = env.store
    val cap = store.captions
    var tab by rememberSaveable(layerId) { mutableIntStateOf(0) }
    var transcript by remember(layerId) { mutableStateOf(false) }
    val tabs = listOf(
        PanelTab("0", stringResource(R.string.fn_cap_tab_list), glyph = CupertinoGlyph.CaptionsBubble, tag = "captions.tab.list"),
        PanelTab("1", stringResource(R.string.tx_tab_style), glyph = CupertinoGlyph.Paintbrush, tag = "captions.tab.style"),
        PanelTab("2", stringResource(R.string.caption_star_setup), glyph = CupertinoGlyph.Gear, tag = "captions.tab.setup"),
        PanelTab("3", stringResource(R.string.home_presets_short), glyph = CupertinoGlyph.Sparkles, tag = "captions.tab.presets"),
    )
    // As linhas daqui não têm keyframe: o ◆ de outro painel não pode ficar aceso no trilho.
    DisposableEffect(Unit) { Model3DKeys.clear(); onDispose { Model3DKeys.clear() } }
    AmParams {
        PanelFrame(
            rail = PanelRail(onBack = env.onClose, supportsAnimation = false),
            modifier = Modifier.testTag("captions.panel"),
            tabs = tabs, selectedTab = tab.toString(), onTab = { tab = it.toInt() }, scrollContent = false,
        ) {
            when (tab) {
                0 -> Column(Modifier.fillMaxSize()) {
                    if (cap.words.isNotEmpty()) Box(Modifier.padding(horizontal = 6.dp).padding(top = FxRow.Gap)) {
                        com.aurea.aurea.ui.ds.FxSegmented(listOf(stringResource(R.string.fn_cap_tab_list), stringResource(R.string.fn_cap_tab_transcript)),
                            if (transcript) 1 else 0, { transcript = it == 1 }, Modifier.fillMaxWidth(), tag = "captions.list.mode")
                    }
                    Box(Modifier.weight(1f).fillMaxWidth()) {
                        when {
                            transcript && cap.words.isNotEmpty() -> CaptionTranscriptTab(cap, store)
                            cap.track != null -> CaptionListTab(cap, store, onOwnStyle = { tab = 1 }, onConverted = env.onClose)
                            else -> CapPage("prepare") { CaptionPrepareAm(cap) }
                        }
                    }
                }
                1 -> CapPage("style") { CaptionStyleAm(env, cap, onSaved = { tab = 3 }) }
                2 -> CapPage("setup") { CaptionSetupAm(env, cap) }
                else -> CapPage("presets") { CaptionPresetsAm(env, cap) }
            }
        }
    }
}

/** Nenhuma camada com fala escolhida: as faixas de legenda e os clipes, uma linha para cada. */
@Composable
internal fun CaptionPickLayerAm(env: PanelEnv, sources: List<com.aurea.aurea.engine.LayerRow>) {
    val store = env.store
    val tracks = store.captionTracks.mapTo(HashSet()) { it.layer }
    AmParams {
        CapPage("pick") {
            AmCard(stringResource(R.string.cap053_create_title), tag = "captions.pick") {
                KitHint(stringResource(R.string.sh_add_captions_need_speech))
                store.editingLayers.filter { it.id in tracks }.forEach { l -> AmNavRow(CupertinoGlyph.CaptionsBubble, l.name, "captions.pick.${l.id}") { store.select(l.id) } }
                sources.filter { it.id !in tracks }.forEach { l -> AmNavRow(null, l.name, "captions.pick.${l.id}") { store.select(l.id) } }
            }
        }
    }
}

/** A página rolável de uma aba: 6 dp de margem (a dos cartões) e cada aba com a própria posição. */
@Composable
private fun CapPage(id: String, content: @Composable ColumnScope.() -> Unit) = key(id) {
    Column(Modifier.fillMaxSize().verticalScroll(remember { ScrollState(0) }).padding(horizontal = 6.dp).padding(bottom = 24.dp), content = content)
}

/** Andamento, erro e aviso (o mesmo em todas as abas), em linhas do painel. */
@Composable
private fun CapStatusAm(cap: CaptionsState) {
    cap.busy?.let {
        KitHint(it)
        AmNavRow(CupertinoGlyph.Xmark, stringResource(R.string.common_cancel), "captions.cancel", chevron = false) { cap.cancelTranscription() }
    }
    cap.error?.let { CapNoteAm(it, AureaColors.Danger) }
    cap.notice?.let { CapNoteAm(it, AureaColors.FxTipText) }
}

@Composable
private fun CapNoteAm(text: String, color: Color) =
    Text(text, Modifier.padding(horizontal = 11.dp, vertical = 6.dp), style = AureaType.Base.merge(TextStyle(fontSize = 12.5.sp, color = color)))

/** Sem legendas ainda: gerar pela fala ou trazer um arquivo. */
@Composable
private fun CaptionPrepareAm(cap: CaptionsState) {
    val srt = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> uri?.let { cap.importSrt(it) } }
    CapStatusAm(cap)
    AmCard(stringResource(R.string.cap053_create_title), tag = "captions.create") {
        KitHint(stringResource(R.string.cap053_no_captions))
        AmNavRow(CupertinoGlyph.CaptionsBubble, stringResource(R.string.panel_gerar_legendas), "captions.generate", enabled = cap.lookEnabled, chevron = false) {
            if (cap.words.isNotEmpty()) cap.generate() else cap.transcribe(cap.speechLanguage)
        }
        AmNavRow(CupertinoGlyph.ArrowDownToLine, stringResource(R.string.cap053_import), "captions.import", enabled = cap.lookEnabled) { srt.launch(CaptionFileTypes) }
    }
}

private val CaptionFileTypes = arrayOf("application/x-subrip", "text/vtt", "text/*", "application/octet-stream")

/**
 * Uma régua que muda as opções da legenda. O arrasto inteiro é UM passo de desfazer (cada valor
 * vai ao motor, dentro do mesmo gesto). [scale]: o que a pessoa lê = valor × escala (% na maioria).
 */
@Composable
private fun CapRuler(
    env: PanelEnv, label: String, value: Float, min: Float, max: Float, tag: String, gesture: String,
    scale: Float = 100f, unit: String = "%", decimals: Int = 0, step: Float = 0.5f, default: Float? = null, set: (Float) -> Unit,
) = HumanRow(
    env, label, value * scale, step, min * scale, max * scale, unit, decimals, default?.times(scale),
    onStart = { env.store.beginGesture(gesture) }, onValue = { set((it / scale).coerceIn(min, max)) },
    onEnd = { env.store.endGesture() }, onCommit = { set((it / scale).coerceIn(min, max)) }, keyTag = tag,
)

/** Número inteiro (palavras, linhas, letras, quadros): a régua anda de um em um e só grava o que mudou. */
@Composable
private fun CapCount(env: PanelEnv, label: String, value: Int, range: IntRange, tag: String, gesture: String, default: Int, set: (Int) -> Unit) {
    // Entre um inteiro e outro o dedo segue na régua sem mandar nada ao motor.
    var live by remember(value) { mutableStateOf(value.toFloat()) }
    val apply: (Float) -> Unit = { live = it; val n = it.roundToInt().coerceIn(range); if (n != value) set(n) }
    HumanRow(env, label, live, 0.06f, range.first.toFloat(), range.last.toFloat(), "", 0, default.toFloat(),
        onStart = { env.store.beginGesture(gesture) }, onValue = apply, onEnd = { env.store.endGesture(); live = live.roundToInt().toFloat() },
        onCommit = apply, keyTag = tag)
}

/** Cor da legenda: abre o seletor do app; a sessão inteira vira um passo de desfazer. */
@Composable
private fun CapColor(env: PanelEnv, label: String, color: FloatArray, tag: String, alpha: Boolean = true, set: (FloatArray) -> Unit) =
    AmColorRow(label, swatchColor(color[0], color[1], color[2], color.getOrElse(3) { 1f }), Modifier.testTag(tag), tag) {
        env.store.beginGesture(tag)
        env.openColor(ColorRequest(floatArrayOf(color[0], color[1], color[2], color.getOrElse(3) { 1f }),
            onChange = { r, g, b, a -> set(floatArrayOf(r, g, b, if (alpha) a else 1f)) }, onDone = { env.store.endGesture() }, withAlpha = alpha))
    }

/**
 * Cartão de uma parte da aparência que pode ficar "do estilo": o interruptor diz se a parte
 * aparece; o ↺ no fim devolve ao modelo (só quando foi mexida).
 */
@Composable
private fun CapPart(
    cap: CaptionLookTarget, title: String, tag: String, bit: Int, on: Boolean, startOpen: Boolean = true,
    onSwitch: (Boolean) -> Unit, content: @Composable ColumnScope.() -> Unit,
) = AmCard(title, tag = tag, startOpen = startOpen, on = on, onSwitch = onSwitch) {
    content()
    if (cap.settings.has(bit)) CapFromStyle(tag) { cap.update { it.with(bit, false) } }
}

/** "Do estilo": desliga o ajuste próprio desta parte. */
@Composable
private fun CapFromStyle(tag: String, onClick: () -> Unit) =
    AmNavRow(CupertinoGlyph.ArrowCounterclockwise, stringResource(R.string.cap046_from_style), "$tag.fromStyle", chevron = false, onClick = onClick)

/** A amostra do texto com a aparência de agora. */
@Composable
private fun CapSampleAm(cap: CaptionLookTarget) {
    val p = cap.preview ?: return
    Box(Modifier.padding(top = FxRow.Gap).fillMaxWidth().clip(RoundedCornerShape(5.dp)).background(Color(0xFF3A3F48)).padding(vertical = 12.dp).testTag("captions.sample"),
        contentAlignment = Alignment.Center) { CaptionSample(p, stringResource(R.string.cap046_sample), 20.sp) }
}

@Composable
private fun CaptionStyleAm(env: PanelEnv, cap: CaptionsState, onSaved: () -> Unit) {
    val store = env.store
    val chosen = cap.selectedBlocks
    val track = cap.track
    var onChosen by remember(track?.layer) { mutableStateOf(chosen.isNotEmpty()) }
    val blocks = remember(chosen, track?.layer) { if (chosen.isNotEmpty() && track != null) cap.blockLook(chosen) else null }
    val onBlocks = onChosen && blocks != null
    val target: CaptionLookTarget = if (onBlocks && blocks != null) blocks else cap
    val s = target.settings
    var fonts by remember { mutableStateOf(false) }
    if (fonts) com.aurea.aurea.editor.FontBrowserDialog(store, onPick = { f ->
        target.update { it.with(CaptionLook.FONT, true).copy(fontFamily = f.family, fontWeight = f.weight, fontItalic = f.italic,
            fontPath = if (f.imported) f.path else "") }
        com.aurea.aurea.editor.FontPrefs.recordUse(f)
        fonts = false
    }, onDismiss = { fonts = false })
    fun reset(defaults: CaptionSettings.() -> Float) = CaptionSettings().defaults()

    CapStatusAm(cap)
    if (track != null && chosen.isNotEmpty()) Box(Modifier.padding(top = FxRow.Gap).clip(RoundedCornerShape(5.dp)).background(AureaColors.FxListSurface)) {
        AmChoiceRow(stringResource(R.string.cap053_apply_to), listOf(stringResource(R.string.cap053_scope_track), stringResource(R.string.cap053_scope_selected, chosen.size)),
            if (onBlocks) 1 else 0, "captions.scope") { onChosen = it == 1 }
    }
    CapSampleAm(target)

    AmCard(stringResource(R.string.panel_texto), tag = "captions.text") {
        val font = if (s.has(CaptionLook.FONT)) s.fontFamily.ifEmpty { null } else null
        AmNavRow(CupertinoGlyph.Textformat, stringResource(R.string.panel_fonte), "captions.font", font ?: stringResource(R.string.cap046_from_style), enabled = target.lookEnabled) { fonts = true }
        if (!onBlocks) CapRuler(env, stringResource(R.string.panel_tamanho), s.sizeFrac, 0.02f, 0.25f, "captions.size", "tamanho da legenda", decimals = 1, step = 0.05f,
            default = reset { sizeFrac }) { v -> cap.update(custom = false) { it.copy(sizeFrac = v) } }
        // Sem cor própria, a amostra mostra a do modelo.
        CapColor(env, stringResource(R.string.panel_cor), if (s.has(CaptionLook.FILL)) s.fill else target.preview?.fill ?: s.fill, "captions.fill") { c ->
            target.update { it.with(CaptionLook.FILL, true).copy(fill = c) }
        }
        AmToggleRow(stringResource(R.string.pn_caption_uppercase), s.uppercase, Modifier.testTag("captions.uppercase")) { v -> target.update(custom = false) { it.copy(uppercase = v) } }
        AmChoiceRow(stringResource(R.string.cap053_align), listOf(stringResource(R.string.cap053_align_left), stringResource(R.string.cap053_align_center),
            stringResource(R.string.cap053_align_right)), s.align.coerceIn(0, 2), "captions.align") { i -> target.update { it.with(CaptionLook.LAYOUT, true).copy(align = i) } }
        CapRuler(env, stringResource(R.string.cap053_line_spacing), s.lineSpacing, 0.8f, 2f, "captions.lineSpacing", "entrelinha da legenda",
            default = reset { lineSpacing }) { v -> target.update { it.with(CaptionLook.LAYOUT, true).copy(lineSpacing = v) } }
        val own = CaptionLook.FONT or CaptionLook.FILL or CaptionLook.LAYOUT
        if (s.has(own)) CapFromStyle("captions.text") { target.update { it.with(own, false) } }
    }

    AmCard(stringResource(R.string.caption_star_motion), tag = "captions.motion") {
        if (!onBlocks) CapCount(env, stringResource(R.string.pn_caption_words_per_caption), if (s.mode == 1) 1 else s.maxWords, 1..12, "captions.words",
            "palavras por legenda", 4) { cap.setWordsPerBlock(it) }
        val motion = if (s.style == 5) 2 else if (s.highlight) 1 else 0
        AmChoiceRow(stringResource(R.string.ui3d_tab_anim), listOf(stringResource(R.string.caption_star_cut), stringResource(R.string.pn_caption_style_highlight),
            stringResource(R.string.edt_tp_pop)), motion, "captions.motion.kind", enabled = target.lookEnabled) { i ->
            target.update { it.copy(style = listOf(0, 2, 5)[i], motion = 0, highlight = i != 0) }
        }
    }

    AmCard(stringResource(R.string.pn_caption_style_highlight), tag = "captions.highlight", on = s.highlight,
        onSwitch = { v -> target.update(custom = false) { it.copy(highlight = v) } }) {
        CapColor(env, stringResource(R.string.panel_cor), s.highlightColor, "captions.highlight.color", alpha = false) { c -> target.update { it.copy(highlightColor = c.copyOf(3)) } }
    }

    // As partes: o estado de agora vem da amostra do motor (modelo + o que foi mexido).
    val p = target.preview
    val stroke = if (s.has(CaptionLook.STROKE)) s.strokeFrac else p?.strokeFrac ?: 0f
    CapPart(target, stringResource(R.string.panel_contorno), "captions.stroke", CaptionLook.STROKE, stroke > 0.001f, startOpen = false, onSwitch = { v ->
        target.update { it.with(CaptionLook.STROKE, true).copy(strokeFrac = if (v) reset { strokeFrac } else 0f, stroke = strokeOf(target)) }
    }) {
        CapRuler(env, stringResource(R.string.panel_espessura), stroke, 0f, 0.3f, "captions.stroke.width", "contorno da legenda", step = 0.1f, default = reset { strokeFrac }) { v ->
            target.update { it.copy(strokeFrac = v, stroke = strokeOf(target)).with(CaptionLook.STROKE, true) }
        }
        CapColor(env, stringResource(R.string.panel_cor), strokeOf(target), "captions.stroke.color") { c ->
            target.update { it.copy(stroke = c, strokeFrac = if (it.has(CaptionLook.STROKE)) it.strokeFrac else stroke).with(CaptionLook.STROKE, true) }
        }
    }

    val box = if (s.has(CaptionLook.BOX)) s.box else p?.box == true
    CapPart(target, stringResource(R.string.panel_fundo), "captions.box", CaptionLook.BOX, box, startOpen = false, onSwitch = { v ->
        target.update { it.copy(box = v, boxColor = boxOf(target)).with(CaptionLook.BOX, true) }
    }) {
        CapColor(env, stringResource(R.string.panel_cor), boxOf(target), "captions.box.color") { c -> target.update { it.copy(box = true, boxColor = c).with(CaptionLook.BOX, true) } }
        CapRuler(env, stringResource(R.string.cap_am_margin), s.boxPadding, 0f, 1f, "captions.box.padding", "margem do fundo da legenda", default = reset { boxPadding }) { v ->
            target.update { it.copy(boxPadding = v, box = true, boxColor = boxOf(target)).with(CaptionLook.BOX, true) }
        }
        CapRuler(env, stringResource(R.string.cap_am_corners), s.boxRadius, 0f, 1f, "captions.box.radius", "cantos do fundo da legenda", default = reset { boxRadius }) { v ->
            target.update { it.copy(boxRadius = v, box = true, boxColor = boxOf(target)).with(CaptionLook.BOX, true) }
        }
    }

    val shadow = if (s.has(CaptionLook.SHADOW)) s.shadow else p?.shadow == true
    CapPart(target, stringResource(R.string.panel_sombra), "captions.shadow", CaptionLook.SHADOW, shadow, startOpen = false, onSwitch = { v ->
        target.update { it.copy(shadow = v, shadowColor = shadowOf(target)).with(CaptionLook.SHADOW, true) }
    }) {
        CapColor(env, stringResource(R.string.panel_cor), shadowOf(target), "captions.shadow.color") { c -> target.update { it.copy(shadow = true, shadowColor = c).with(CaptionLook.SHADOW, true) } }
        CapRuler(env, stringResource(R.string.cap_am_blur), s.shadowBlur, 0f, 0.5f, "captions.shadow.blur", "desfoque da sombra da legenda", step = 0.2f, default = reset { shadowBlur }) { v ->
            target.update { it.copy(shadowBlur = v, shadow = true, shadowColor = shadowOf(target)).with(CaptionLook.SHADOW, true) }
        }
    }

    if (!onBlocks) AmCard(stringResource(R.string.cap_am_position), tag = "captions.position") {
        CapRuler(env, stringResource(R.string.cap_am_height), s.posY, 0.1f, 0.9f, "captions.posY", "altura da legenda", step = 0.2f, default = reset { posY }) { v ->
            cap.update(custom = false) { it.copy(posY = v) }
        }
    }
    if (onBlocks && blocks != null) {
        val own = track?.segments?.any { it.id in chosen && it.look != null } == true
        AmNavRow(CupertinoGlyph.ArrowCounterclockwise, stringResource(R.string.cap046_block_use_track), "captions.useTrack", enabled = own && blocks.lookEnabled, chevron = false) { blocks.clear() }
    } else CaptionSavePresetButton(cap, onSaved)
}

// Ao ligar uma parte que vinha do modelo, a cor de partida é a que está na tela.
private fun strokeOf(cap: CaptionLookTarget) = if (cap.settings.has(CaptionLook.STROKE)) cap.settings.stroke else cap.preview?.takeIf { it.strokeFrac > 0.001f }?.stroke ?: cap.settings.stroke
private fun boxOf(cap: CaptionLookTarget) = if (cap.settings.has(CaptionLook.BOX)) cap.settings.boxColor else cap.preview?.takeIf { it.box }?.boxColor ?: cap.settings.boxColor
private fun shadowOf(cap: CaptionLookTarget) = if (cap.settings.has(CaptionLook.SHADOW)) cap.settings.shadowColor else cap.preview?.takeIf { it.shadow }?.shadowColor ?: cap.settings.shadowColor

@Composable
private fun CaptionSetupAm(env: PanelEnv, cap: CaptionsState) {
    val s = cap.settings
    val idle = cap.busy == null
    var translate by remember { mutableStateOf(false) }
    val srt = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> uri?.let { cap.importSrt(it) } }
    fun set(f: (CaptionSettings) -> CaptionSettings) = cap.update(custom = false, f = f)
    CapStatusAm(cap)
    AmCard(stringResource(R.string.cap053_transcribe_title), tag = "captions.speech") {
        CaptionSpeechLanguagePicker(cap.speechLanguage, idle, Modifier.padding(horizontal = 11.dp), onPick = cap::chooseLanguage)
        // Memória e arquivo baixado mudam entre uma transcrição e outra, não a cada quadro.
        val fits = remember(cap.busy) { WhisperQuality.entries.map { cap.qualityFits(it) } }
        val ready = remember(cap.busy) { WhisperQuality.entries.map { cap.qualityDownloaded(it) } }
        val q = cap.quality
        AmChoiceRow(stringResource(R.string.cap_am_quality), WhisperQuality.entries.map { stringResource(it.label) }, q.ordinal, "captions.quality", enabled = idle) {
            if (fits[it]) cap.chooseQuality(WhisperQuality.entries[it])
        }
        when {
            !fits[q.ordinal] -> CapNoteAm(stringResource(R.string.cap025_quality_unavailable), AureaColors.Danger)
            !ready[q.ordinal] -> CapNoteAm(stringResource(R.string.cap025_quality_needs_download, q.megabytes), AureaColors.FxTipText)
        }
        AmToggleRow(stringResource(R.string.beta_translate_english), translate) { translate = it }
        AmNavRow(CupertinoGlyph.CaptionsBubble, stringResource(if (cap.words.isNotEmpty()) R.string.panel_transcrever_novo else R.string.panel_gerar_legendas),
            "captions.transcribe", enabled = idle, chevron = false) { cap.transcribe(cap.speechLanguage, translateEnglish = translate) }
        AmNavRow(CupertinoGlyph.ArrowDownToLine, stringResource(R.string.cap053_import), "captions.import", enabled = idle) { srt.launch(CaptionFileTypes) }
    }
    AmCard(stringResource(R.string.cap053_create_title), tag = "captions.layout") {
        if (s.mode == 0) {
            AmChoiceRow(stringResource(R.string.pn_caption_lines), listOf("1", "2"), s.maxLines - 1, "captions.lines") { i -> set { it.copy(maxLines = i + 1) } }
            CapCount(env, stringResource(R.string.pn_caption_chars_per_line), s.maxChars, 8..60, "captions.chars", "letras por linha", 18) { n -> set { it.copy(maxChars = n) } }
        }
        CapRuler(env, stringResource(R.string.cap053_min_duration), s.minDurationSec, 0.1f, 5f, "captions.minDuration", "duração mínima da legenda", scale = 1f, unit = "s",
            decimals = 1, step = 0.01f, default = 0.8f) { v -> set { it.copy(minDurationSec = (v * 10).roundToInt() / 10f) } }
        CapCount(env, stringResource(R.string.cap_am_gap), s.gapFrames, 0..30, "captions.gap", "intervalo entre legendas", 0) { n -> set { it.copy(gapFrames = n) } }
        AmToggleRow(stringResource(R.string.cap053_break_sentence), s.breakOnSentence) { v -> set { it.copy(breakOnSentence = v) } }
        AmToggleRow(stringResource(R.string.pn_caption_break_pauses), s.breakOnPause) { v -> set { it.copy(breakOnPause = v) } }
        AmToggleRow(stringResource(R.string.pn_caption_remove_fillers), s.removeFillers) { v -> set { it.copy(removeFillers = v) } }
        // Linhas, duração e intervalo só valem ao criar ou refazer: o botão fica junto delas.
        AmNavRow(CupertinoGlyph.Arrow2Squarepath, stringResource(if (cap.captionCount == 0) R.string.pn_caption_create else R.string.pn_caption_redo), "captions.redo",
            enabled = cap.words.isNotEmpty() && idle, chevron = false) { cap.generate() }
        if (cap.captionCount > 0) AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.pn_caption_remove_n, cap.captionCount), "captions.removeAll",
            enabled = idle, danger = true, chevron = false) { cap.removeAll() }
    }
}

@Composable
private fun CaptionPresetsAm(env: PanelEnv, cap: CaptionsState) {
    val chosen = cap.selectedBlocks
    var onBlocks by remember { mutableStateOf(false) }
    val target = remember(onBlocks, chosen, cap.track?.layer) { if (onBlocks && chosen.isNotEmpty() && cap.track != null) cap.blockLook(chosen) else cap }
    CapStatusAm(cap)
    AmCard(stringResource(R.string.cap046_templates), tag = "captions.templates") {
        if (chosen.isNotEmpty()) AmChoiceRow(stringResource(R.string.cap053_apply_to),
            listOf(stringResource(R.string.cap053_scope_track), stringResource(R.string.cap053_scope_selected, chosen.size)),
            if (onBlocks) 1 else 0, "captions.templates.scope") { onBlocks = it == 1 }
        CaptionTemplateGrid(target)
    }
    AmCard(stringResource(R.string.edt_cp_title), tag = "captions.library") { Column(Modifier.padding(horizontal = 11.dp)) { CaptionPresetBrowser(cap) } }
}

/** Os modelos todos à vista, em três colunas (no lugar da fileira que rolava de lado). */
@Composable
private fun CaptionTemplateGrid(cap: CaptionLookTarget) {
    val enabled = cap.lookEnabled
    cap.templates.chunked(3).forEach { row ->
        Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp, vertical = 3.dp), horizontalArrangement = androidx.compose.foundation.layout.Arrangement.spacedBy(6.dp)) {
            row.forEach { t ->
                val name = captionTemplateName(t)
                val on = cap.templateId == t.id
                val shape = RoundedCornerShape(6.dp)
                Column(Modifier.weight(1f).testTag("captions.template.${t.id}")
                    .semantics(mergeDescendants = true) { selected = on; role = Role.RadioButton; contentDescription = name }
                    .tocavel(enabled = enabled, shrink = 0.97f) { cap.applyTemplate(t.id) }, horizontalAlignment = Alignment.CenterHorizontally) {
                    Box(Modifier.fillMaxWidth().height(50.dp).clip(shape).background(Color(0xFF3A3F48))
                        .border(if (on) 1.5.dp else 0.dp, if (on) AureaColors.Accent else Color.Transparent, shape), contentAlignment = Alignment.Center) {
                        CaptionSample(t.preview, "Aa", 22.sp)
                    }
                    Text(name, maxLines = 1, overflow = androidx.compose.ui.text.style.TextOverflow.Ellipsis, modifier = Modifier.padding(vertical = 4.dp),
                        style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, color = if (on) AureaColors.Accent else AureaColors.Text)))
                }
            }
            repeat(3 - row.size) { Box(Modifier.weight(1f)) }
        }
    }
}
