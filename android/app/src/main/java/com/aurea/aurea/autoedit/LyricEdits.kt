package com.aurea.aurea.autoedit

import android.app.Application
import android.graphics.Typeface
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.captions.SpeechLanguages
import com.aurea.aurea.captions.WhisperModels
import com.aurea.aurea.captions.WhisperQuality
import com.aurea.aurea.editor.MenuSection
import com.aurea.aurea.editor.ShellMenuSheet
import com.aurea.aurea.editor.panels.CaptionSpeechLanguagePicker
import com.aurea.aurea.effects.rememberReduceMotion
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.max

// =============================================================================
// 1.2.0 Biblioteca de edits: edits de LETRA aplicados à música que o usuário
// escolhe. A letra vem do Whisper do aparelho (nada sai do aparelho); a
// montagem é do motor (Engine::lyric_edit). Par do iOS: LyricEditsView.swift.
// =============================================================================

/** Um edit da biblioteca (o id é o do motor, autoedit/LyricEdit.hpp). */
internal data class LyricEditTemplate(val id: String, val title: Int, val description: Int)

internal val LyricEditTemplates = listOf(
    LyricEditTemplate("tipografia", R.string.edits_tipografia, R.string.edits_tipografia_desc),
)

class LyricEditState(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val whisperQuality: () -> WhisperQuality,
    private val onDone: (Long, String) -> Unit,
) {
    private val preferences = app.getSharedPreferences("aurea.autoedit", android.content.Context.MODE_PRIVATE)
    /** Camada da música com a folha aberta (nulo = fechada). */
    var target by mutableStateOf<Long?>(null)
        private set
    var edit by mutableStateOf(LyricEditTemplates.first().id)
    var language by mutableStateOf(defaultLanguage())
        private set
    /** Letra colada (a letra ou a tradução); vazia = as palavras ouvidas. */
    var lyrics by mutableStateOf("")
    var running by mutableStateOf(false)
        private set
    /** true ouvindo a letra; false montando. */
    var listening by mutableStateOf(false)
        private set
    var percent by mutableIntStateOf(0)
        private set
    var error by mutableStateOf<String?>(null)
        private set
    private var job: Job? = null
    /** Home › Edit de música: abre a folha na 1ª música do projeto desta geração. */
    private var armedGeneration = -1L

    /** Música: idioma automático por padrão (a música costuma ser de outro idioma que o do aparelho). */
    private fun defaultLanguage(): String? {
        if (!preferences.contains("lyricLanguage")) return null
        return SpeechLanguages.canonicalCode(preferences.getString("lyricLanguage", ""))
    }

    fun selectLanguage(code: String?) {
        language = SpeechLanguages.canonicalCode(code)
        preferences.edit().putString("lyricLanguage", language.orEmpty()).apply()
    }

    fun open(layer: Long) {
        if (running) return
        target = layer; error = null; percent = 0
    }

    fun close() {
        if (running) cancel()
        target = null
    }

    fun armForProject(generation: Long) { armedGeneration = generation }

    /** Chamado quando as camadas mudam: a música importada pela Home abre a folha. */
    fun onLayers(generation: Long, firstMusic: Long?) {
        if (armedGeneration < 0) return
        if (generation > armedGeneration) { armedGeneration = -1; return }
        if (generation == armedGeneration && firstMusic != null) { armedGeneration = -1; open(firstMusic) }
    }

    fun cancel() {
        job?.cancel()
        engine.captionProgress(true)
    }

    fun start() {
        val layer = target ?: return
        if (running) return
        running = true; error = null; percent = 0; listening = true
        val lang = language.orEmpty()
        val editId = edit
        val pasted = lyrics.trim()
        job = scope.launch {
            try {
                val words = withContext(Dispatchers.IO) { transcribe(layer, lang) }
                if (words.length() == 0) { error = AppText.get(app, R.string.edits_no_words); return@launch }
                listening = false
                val request = JSONObject().put("edit", editId).put("language", lang.ifEmpty { "pt" })
                    .put("seed", (System.currentTimeMillis() and 0x7fffffff).toInt())
                    .put("label", AppText.get(app, LyricEditTemplates.firstOrNull { it.id == editId }?.title ?: R.string.edits_tipografia))
                    .put("words", words).apply { if (pasted.isNotEmpty()) put("lyrics", pasted) }.toString()
                val raw = withContext(Dispatchers.Default) { engine.lyricEdit(layer, request) }
                val result = runCatching { JSONObject(raw) }.getOrNull()
                if (result != null && result.optBoolean("ok")) {
                    running = false
                    target = null
                    onDone(result.optLong("layer"), AppText.get(app, R.string.edits_done))
                } else {
                    error = when (result?.optString("error")) {
                        "words" -> AppText.get(app, R.string.edits_no_words)
                        "layer" -> AppText.get(app, R.string.edits_need_music)
                        else -> AppText.get(app, R.string.edits_failed)
                    }
                }
            } catch (cancelled: CancellationException) {
                error = AppText.get(app, R.string.autoedit_cancelled)
                throw cancelled
            } catch (failure: Exception) {
                error = (failure as? WhisperModels.Failure)?.message ?: AppText.get(app, R.string.edits_failed)
            } finally {
                running = false
                listening = false
            }
        }
    }

    /** Whisper local (o mesmo modelo das legendas), em segundos da mídia. */
    private suspend fun transcribe(layer: Long, language: String): JSONArray {
        val quality = WhisperModels.usable(app, whisperQuality())
        val model = WhisperModels.prepare(app, quality) { }
        val ticker = scope.launch { while (isActive) { delay(300); percent = engine.captionProgress().coerceIn(0, 99) } }
        try {
            val list = JSONArray()
            engine.transcribeLyrics(layer, model.absolutePath, language).lineSequence().forEach { line ->
                val f = line.split('\t', limit = 3)
                val a = f.getOrNull(0)?.toDoubleOrNull()
                val b = f.getOrNull(1)?.toDoubleOrNull()
                if (f.size == 3 && a != null && b != null && f[2].isNotBlank()) list.put(JSONObject().put("text", f[2].trim()).put("start", a).put("end", b))
            }
            return list
        } finally { ticker.cancel() }
    }
}

// -----------------------------------------------------------------------------
// A folha
// -----------------------------------------------------------------------------

@Composable
internal fun LyricEditsSheet(store: EditorStore) {
    val state = store.lyricEdits
    ShellMenuSheet(onDismiss = { state.close() }, maxHeightFraction = 0.88f) {
        Column(Modifier.fillMaxWidth().testTag("edits.sheet")) {
            Text(
                stringResource(R.string.edits_title),
                modifier = Modifier.padding(start = 20.dp, end = 20.dp, top = 6.dp).semantics { heading() },
                style = AureaType.Base.merge(TextStyle(fontSize = 17.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)),
            )
            Text(
                stringResource(R.string.edits_subtitle),
                modifier = Modifier.padding(horizontal = 20.dp, vertical = 4.dp),
                style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)),
            )
            val enabled = !state.running
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 10.dp), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                LyricEditTemplates.forEach { template ->
                    val active = template.id == state.edit
                    val name = stringResource(template.title)
                    val desc = stringResource(template.description)
                    Column(
                        Modifier.width(176.dp)
                            .semantics(mergeDescendants = true) { selected = active; role = Role.RadioButton; contentDescription = "$name. $desc" }
                            .testTag("edits.template.${template.id}")
                            .tocavel(enabled = enabled, shrink = 0.97f) { state.edit = template.id },
                    ) {
                        TipografiaPreview(active, enabled)
                        Spacer(Modifier.height(6.dp))
                        Text(name, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, fontWeight = FontWeight.W600,
                            color = if (active) AureaColors.Text else AureaColors.Muted)))
                        Text(desc, style = AureaType.Base.merge(TextStyle(fontSize = 11.sp, color = AureaColors.Muted)))
                    }
                }
            }
            CaptionSpeechLanguagePicker(
                language = state.language,
                enabled = enabled,
                modifier = Modifier.padding(horizontal = 20.dp).testTag("edits.language"),
                label = stringResource(R.string.edits_language),
                onPick = state::selectLanguage,
            )
            MenuSection(stringResource(R.string.edits_lyrics))
            androidx.compose.material3.OutlinedTextField(
                value = state.lyrics,
                onValueChange = { state.lyrics = it.take(20000) },
                enabled = enabled,
                placeholder = { Text(stringResource(R.string.edits_lyrics_hint), style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted))) },
                textStyle = AureaType.Base.merge(TextStyle(fontSize = 14.sp, color = AureaColors.Text)),
                minLines = 3, maxLines = 6,
                modifier = Modifier.fillMaxWidth().padding(horizontal = 16.dp).testTag("edits.lyrics"),
            )
            Spacer(Modifier.height(10.dp))
            if (state.running) {
                val label = stringResource(if (state.listening) R.string.edits_listening else R.string.edits_building)
                Column(Modifier.fillMaxWidth().padding(horizontal = 20.dp, vertical = 6.dp).testTag("edits.progress")
                    .semantics(mergeDescendants = true) { stateDescription = "$label ${state.percent}%" }) {
                    Text(if (state.listening) "$label · ${state.percent}%" else label,
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)))
                    Spacer(Modifier.height(6.dp))
                    if (state.listening) LinearProgressIndicator(progress = { state.percent / 100f }, modifier = Modifier.fillMaxWidth(), color = AureaColors.Accent)
                    else LinearProgressIndicator(modifier = Modifier.fillMaxWidth(), color = AureaColors.Accent)
                }
            }
            state.error?.let {
                Text(it, modifier = Modifier.padding(horizontal = 20.dp, vertical = 6.dp).testTag("edits.error"),
                    style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Warning)))
            }
            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                if (state.running) {
                    EditsButton(R.string.autoedit_cancel, "edits.cancel", primary = false, Modifier.weight(1f)) { state.cancel() }
                } else {
                    EditsButton(R.string.autoedit_close, "edits.close", primary = false, Modifier.weight(1f)) { state.close() }
                    EditsButton(R.string.edits_apply, "edits.start", primary = true, Modifier.weight(1f)) { state.start() }
                }
            }
        }
    }
}

@Composable
private fun EditsButton(label: Int, tag: String, primary: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val text = stringResource(label)
    Box(
        modifier.height(46.dp).clip(RoundedCornerShape(12.dp))
            .background(if (primary) AureaColors.Accent else AureaColors.Chip)
            .testTag(tag)
            .semantics { role = Role.Button; contentDescription = text }
            .tocavel(shrink = 1f, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, fontWeight = FontWeight.W600,
            color = if (primary) AureaColors.OnAccent else AureaColors.Text)))
    }
}

/**
 * Miniatura viva da Tipografia (16:9), no tempo da referência: "era" no claro,
 * "dezembro" no preto, o destaque digitado letra a letra com o fundo trocando a
 * cada letra e o zoom de entrada quando completa; o claro tremula.
 */
@Composable
private fun TipografiaPreview(active: Boolean, enabled: Boolean) {
    val context = LocalContext.current
    val fonts = remember {
        fun load(name: String) = runCatching { FontFamily(Typeface.createFromAsset(context.assets, name)) }.getOrDefault(FontFamily.SansSerif)
        load("BarlowSemiCondensed-Regular.ttf") to load("GreatVibes-Regular.ttf")
    }
    val small = stringResource(R.string.edits_preview_small)
    val hero = stringResource(R.string.edits_preview_hero)
    val reduceMotion = rememberReduceMotion()
    val clock = remember { Animatable(3.2f) }
    LaunchedEffect(reduceMotion, enabled) {
        if (reduceMotion || !enabled) { clock.snapTo(3.2f); return@LaunchedEffect }
        while (true) {
            clock.snapTo(0f)
            clock.animateTo(3.2f, tween(3200, easing = LinearEasing))
        }
    }
    val t = clock.value
    val smallWords = small.split(' ')
    // 0,3 s: 1ª palavra; 0,6 s: a frase; 0,9–1,5 s: o destaque letra a letra.
    val shownSmall = when {
        t < 0.3f -> ""
        t < 0.6f -> smallWords.first()
        else -> small
    }
    val letters = hero.codePointCount(0, hero.length)
    val typed = if (t < 0.9f) 0 else (((t - 0.9f) / 0.6f) * letters).toInt().coerceIn(1, letters)
    val shownHero = if (typed == 0) "" else hero.substring(0, hero.offsetByCodePoints(0, typed))
    val step = when { t < 0.3f -> 0; t < 0.6f -> 1; t < 0.9f -> 2; else -> 2 + typed }
    val light = step % 2 == 1
    // Tremor do claro: cinza sorteado a cada ~33 ms.
    val frame = (t * 30f).toInt()
    val gray = if (light) 0.62f + 0.3f * (((frame * 7919) % 97) / 97f) else 0f
    val ink = if (light) Color(0xFF0A0A0A) else Color(0xFFCCCCCC)
    val done = t >= 1.5f
    val punch = if (done) max(1f, 4f - (t - 1.5f) / 0.1f * 3f) else 1f
    val border = if (active) AureaColors.Accent else Color.Transparent
    Box(
        Modifier.size(width = 176.dp, height = 99.dp).clip(RoundedCornerShape(12.dp))
            .background(Color(gray, gray, gray))
            .border(2.dp, border, RoundedCornerShape(12.dp))
            .clearAndSetSemantics { },
        contentAlignment = Alignment.Center,
    ) {
        if (shownHero.isNotEmpty()) {
            Text(shownHero, maxLines = 1, modifier = Modifier.offset(y = 6.dp).graphicsLayer { scaleX = punch; scaleY = punch },
                style = TextStyle(fontFamily = fonts.second, fontSize = 34.sp, lineHeight = 36.sp, color = ink))
        }
        if (shownSmall.isNotEmpty()) {
            Text(shownSmall, maxLines = 1, modifier = Modifier.offset(y = if (shownHero.isNotEmpty()) (-6).dp else 0.dp),
                style = TextStyle(fontFamily = fonts.first, fontSize = 11.sp, lineHeight = 12.sp, color = ink))
        }
    }
}
