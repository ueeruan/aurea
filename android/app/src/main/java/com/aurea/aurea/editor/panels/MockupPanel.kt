package com.aurea.aurea.editor.panels

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.MockupField
import com.aurea.aurea.editor.MockupState
import com.aurea.aurea.ui.ds.LocalAureaMin
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.AureaType
import kotlin.math.roundToInt

/**
 * 01/2027 — A FICHA DO MODELO: o que se troca sem abrir o grupo (música, textos,
 * imagens, cor, fundo e duração). Escrever e arrastar são um desfazer só. As
 * regras moram no motor (EngineMockups.cpp); gêmeo do iOS: MockupPanelView.swift.
 */
@Composable
internal fun MockupPanel(env: PanelEnv) {
    val store = env.store
    val state = store.mockups
    val layer = store.primary ?: return
    val detail = store.detail
    val sheet = remember(layer, state.revision, detail?.startFrame, detail?.endFrame) { state.sheet(layer) }
    PanelFrame(PanelRail(onBack = env.onClose, supportsAnimation = false)) {
        if (sheet == null) { KitHint(stringResource(R.string.mock_not_model)); return@PanelFrame }
        AmParams {
            if (sheet.music) MusicRow(state, layer, sheet.musicName)
            if (sheet.musicTimed) AmChoiceRow(stringResource(R.string.mock_span), listOf(stringResource(R.string.mock_span_part), stringResource(R.string.mock_span_full)),
                if (sheet.musicWhole) 1 else 0, "mockup.span") { state.set(layer, "span", if (it == 1) "full" else "part") }
            sheet.fields.forEach { f ->
                when (f.type) {
                    "media" -> MediaRow(state, layer, f)
                    "number" -> NumberRow(env, state, layer, f)
                    else -> TextRow(state, layer, f)
                }
            }
            val accent = parseHex(sheet.accent)
            AmColorRow(stringResource(R.string.mock_color), accent, tag = "mockup.accent") {
                var mark = -1L
                env.openColor(ColorRequest(floatArrayOf(accent.red, accent.green, accent.blue, 1f), onChange = { r, g, b, _ ->
                    // O passeio pelo seletor é um passo só.
                    if (mark < 0) mark = state.begin()?.optLong("mark", -1L) ?: -1L
                    state.set(layer, "accent", "#%02X%02X%02X".format((r * 255).roundToInt().coerceIn(0, 255), (g * 255).roundToInt().coerceIn(0, 255), (b * 255).roundToInt().coerceIn(0, 255)), mark)
                }, onDone = {}, withAlpha = false))
            }
            if (sheet.themed) AmChoiceRow(stringResource(R.string.mock_theme), listOf(stringResource(R.string.mock_dark), stringResource(R.string.mock_light)),
                if (sheet.light) 1 else 0, "mockup.theme") { state.set(layer, "theme", if (it == 1) "light" else "dark") }
            val drag = remember(layer) { longArrayOf(-1L) }
            HumanRow(env, stringResource(R.string.mock_duration), sheet.seconds, 0.05f, 0.5f, 3600f, "s", 1, null,
                onStart = { drag[0] = state.begin()?.optLong("mark", -1L) ?: -1L },
                onValue = { state.duration(layer, it, drag[0]) },
                onEnd = { drag[0] = -1L },
                onCommit = { state.duration(layer, it) })
        }
    }
}

internal fun parseHex(hex: String): Color =
    runCatching { Color(android.graphics.Color.parseColor(hex)) }.getOrDefault(Color.White)

@Composable
private fun TextRow(state: MockupState, layer: Long, f: MockupField) {
    var text by remember(layer, f.id) { mutableStateOf(f.value) }
    var focused by remember(layer, f.id) { mutableStateOf(false) }
    var mark by remember(layer, f.id) { mutableLongStateOf(-1L) }
    // Desfazer e refazer mudam o texto por fora.
    if (!focused && text != f.value) text = f.value
    Row(Modifier.fillMaxWidth().padding(vertical = 3.dp), verticalAlignment = Alignment.CenterVertically) {
        AmLabel(f.label, selected = focused)
        Box(
            Modifier.weight(1f).padding(end = 10.dp).heightIn(min = 40.dp).clip(RoundedCornerShape(AureaSkin.radius(5.dp, 10.dp)))
                .background(if (LocalAureaMin.current) AureaColors.Chip else AureaColors.FxLowSurface).padding(horizontal = 11.dp, vertical = 10.dp),
            contentAlignment = Alignment.CenterStart,
        ) {
            BasicTextField(
                text,
                onValueChange = { text = it.take(4000); state.set(layer, f.id, text, mark) },
                maxLines = if (f.type == "lines") 6 else 3, cursorBrush = SolidColor(AureaColors.Accent), textStyle = AureaType.of(14f, color = AureaColors.Text),
                modifier = Modifier.fillMaxWidth().testTag("mockup.field.${f.id}").semantics { contentDescription = f.label }
                    .onFocusChanged {
                        // Uma digitação = um desfazer.
                        if (it.isFocused && !focused) mark = state.begin()?.optLong("mark", -1L) ?: -1L
                        focused = it.isFocused
                    },
            )
        }
    }
}

@Composable
private fun NumberRow(env: PanelEnv, state: MockupState, layer: Long, f: MockupField) {
    val drag = remember(layer, f.id) { longArrayOf(-1L) }
    val whole = f.max - f.min >= 20f
    HumanRow(env, f.label, f.value.toFloatOrNull() ?: f.min, if (whole) 1f else 0.05f, f.min, f.max, "", if (whole) 0 else 1, null,
        onStart = { drag[0] = state.begin()?.optLong("mark", -1L) ?: -1L },
        onValue = { state.set(layer, f.id, it.toString(), drag[0]) },
        onEnd = { drag[0] = -1L },
        onCommit = { state.set(layer, f.id, it.toString()) })
}

@Composable
private fun MediaRow(state: MockupState, layer: Long, f: MockupField) {
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri -> if (uri != null) state.importMedia(layer, f.id, uri) }
    val pick = { picker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageAndVideo)) }
    if (f.value.isEmpty()) AmNavRow(com.aurea.aurea.ui.theme.CupertinoGlyph.Photo, f.label, "mockup.media.${f.id}", value = stringResource(R.string.mock_choose), onClick = pick)
    else {
        val options = listOf(f.value, stringResource(R.string.mock_replace), stringResource(R.string.mock_remove))
        AmChoiceRow(f.label, options, 0, "mockup.media.${f.id}") { when (it) { 1 -> pick(); 2 -> state.clearMedia(layer, f.id) } }
    }
}

@Composable
private fun MusicRow(state: MockupState, layer: Long, name: String) {
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> if (uri != null) state.importMusic(layer, uri) }
    val sounds = remember(layer, state.revision, name) { state.sounds() }
    val none = stringResource(R.string.mock_no_music)
    val options = listOf(name.ifEmpty { none }) + sounds.map { it.name } + stringResource(R.string.mock_import_music) + (if (name.isEmpty()) emptyList() else listOf(none))
    AmChoiceRow(stringResource(R.string.mock_music), options, 0, "mockup.music") {
        when {
            it == 0 -> Unit
            it <= sounds.size -> state.music(layer, sounds[it - 1].layer)
            it == sounds.size + 1 -> picker.launch(arrayOf("audio/*", "video/*"))
            else -> state.music(layer, 0L)
        }
    }
}
