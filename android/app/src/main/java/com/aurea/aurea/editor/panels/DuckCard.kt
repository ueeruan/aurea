package com.aurea.aurea.editor.panels

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import com.aurea.aurea.R
import com.aurea.aurea.editor.layerAudioEnabled
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeypadRequest
import com.aurea.aurea.ui.ds.PropertyRow
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.LayerType
import kotlin.math.roundToInt

/** Os ajustes de "Abaixar com a voz", guardados enquanto o app está aberto. Par do iOS: DuckCard.swift. */
internal object DuckSettings {
    var voice by mutableStateOf<Long?>(null)
    var amount by mutableFloatStateOf(12f)
    var sensitivity by mutableFloatStateOf(50f)
    var down by mutableFloatStateOf(0.2f)
    var up by mutableFloatStateOf(0.5f)
}

/**
 * A música ([music]) fica mais baixa enquanto outra camada (a voz) fala. O motor
 * (`Engine::duck_audio`) acha as falas e grava keyframes de Volume num desfazer só;
 * aplicar de novo com outros números parte do volume de antes.
 */
@Composable
internal fun DuckCard(store: EditorStore, music: Long, locked: Boolean, tag: String, openKeypad: (KeypadRequest) -> Unit) = AmParams {
    val voices = remember(store.editingLayers, music) {
        store.editingLayers.filter {
            it.id != music && (it.kind == LayerType.Audio.kind || it.kind == LayerType.Video.kind) && layerAudioEnabled(store.layerPanelBits(it.id))
        }
    }
    val s = DuckSettings
    val chosen = voices.indexOfFirst { it.id == s.voice }.coerceAtLeast(0)
    var row by remember { mutableStateOf("") }
    val busy = store.duckingAudio
    Column(Modifier.fillMaxWidth().testTag(tag)) {
        AmCard(stringResource(R.string.duck_title), tag = "$tag.card") {
            if (voices.isEmpty()) {
                KitHint(stringResource(R.string.duck_need_voice))
                return@AmCard
            }
            KitHint(stringResource(R.string.duck_hint))
            AmChoiceRow(stringResource(R.string.duck_voice), voices.map { it.name }, chosen, "$tag.voice", enabled = !busy) { s.voice = voices[it].id }
            @Composable
            fun ruler(id: String, label: String, value: Float, step: Float, max: Float, unit: String, decimals: Int, set: (Float) -> Unit) {
                PropertyRow(
                    label = label, value = value, unitsPerDp = step, min = 0f, max = max,
                    format = { (if (decimals == 0) "${it.roundToInt()}" else "%.${decimals}f".format(it).replace('.', ',')) + unit },
                    selected = row == id, onSelect = { row = id }, onGestureStart = {}, onValue = set, onGestureEnd = {},
                    onTapValue = { openKeypad(KeypadRequest(label, value, unit.trim(), 0f, max, decimals) { v -> set(v) }) },
                    modifier = Modifier.testTag("$tag.$id"), enabled = !busy,
                )
            }
            ruler("amount", stringResource(R.string.duck_amount), s.amount, 0.1f, 40f, " dB", 0) { s.amount = it }
            ruler("sensitivity", stringResource(R.string.duck_sensitivity), s.sensitivity, 0.4f, 100f, "%", 0) { s.sensitivity = it }
            ruler("down", stringResource(R.string.duck_down), s.down, 0.01f, 2f, " s", 2) { s.down = it }
            ruler("up", stringResource(R.string.duck_up), s.up, 0.01f, 3f, " s", 2) { s.up = it }
            AmNavRow(CupertinoGlyph.Mic, stringResource(if (busy) R.string.duck_working else R.string.duck_apply), "$tag.apply",
                enabled = !busy && !locked, chevron = false) {
                store.duckAudio(music, voices[chosen].id, s.amount, s.sensitivity, s.down, s.up)
            }
        }
    }
}
