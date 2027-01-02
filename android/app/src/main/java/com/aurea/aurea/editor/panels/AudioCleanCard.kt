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
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import com.aurea.aurea.R
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.KeypadRequest
import com.aurea.aurea.ui.ds.PropertyRow
import com.aurea.aurea.ui.theme.CupertinoGlyph
import kotlin.math.roundToInt

/** Onde cada ajuste começa ao ligar (0..100). */
private const val AUDIO_CLEAN_START = 70f

/**
 * Limpar o som da camada: remover ruído, melhorar a voz e separar a voz da música. O motor
 * (`Engine::clean_layer_audio` / `split_layer_voice`) faz fora da UI; soltar a régua aplica, desligar
 * volta ao original na hora. Par do iOS: AudioCleanCard.swift.
 */
@Composable
internal fun AudioCleanCard(store: EditorStore, layer: Long, locked: Boolean, tag: String, openKeypad: (KeypadRequest) -> Unit) = AmParams {
    val detail = store.detail
    val job = store.audioClean
    val applied = remember(layer, detail, job == null) { store.audioCleanState(layer) }
    // Com o trabalho andando a tela mostra o que foi pedido, não o que ainda toca.
    val asked = job?.takeIf { it.layer == layer && !it.split }
    var denoise by remember(layer, applied, asked) { mutableFloatStateOf((asked?.denoise ?: applied.denoise) * 100f) }
    var voice by remember(layer, applied, asked) { mutableFloatStateOf((asked?.voice ?: applied.voice) * 100f) }
    var row by remember { mutableStateOf("") }
    val free = job == null && !locked
    fun apply() = store.cleanLayerAudio(layer, denoise / 100f, voice / 100f)
    Column(Modifier.fillMaxWidth().testTag(tag)) {
        AmCard(stringResource(R.string.aclean_title), tag = "$tag.card") {
            @Composable
            fun tool(id: String, label: String, value: Float, set: (Float) -> Unit) {
                AmToggleRow(label, value > 0f, Modifier.testTag("$tag.$id.on"), enabled = free) { on -> set(if (on) AUDIO_CLEAN_START else 0f); apply() }
                if (value <= 0f) return
                val amount = stringResource(R.string.aclean_amount)
                PropertyRow(
                    label = amount, value = value, unitsPerDp = 0.4f, min = 1f, max = 100f,
                    format = { "${it.roundToInt()}%" },
                    selected = row == id, onSelect = { row = id }, onGestureStart = {}, onValue = set, onGestureEnd = { apply() },
                    onTapValue = { openKeypad(KeypadRequest(label, value, "%", 1f, 100f, 0) { v -> set(v); apply() }) },
                    modifier = Modifier.testTag("$tag.$id"), enabled = free,
                )
            }
            tool("denoise", stringResource(R.string.aclean_denoise), denoise) { denoise = it }
            tool("voice", stringResource(R.string.aclean_voice), voice) { voice = it }
            if (applied.stale && job == null) AmNavRow(CupertinoGlyph.Mic, stringResource(R.string.aclean_refresh), "$tag.refresh", enabled = free, chevron = false) { apply() }
            if (job == null) AmNavRow(CupertinoGlyph.Mic, stringResource(R.string.aclean_split), "$tag.split", enabled = free, chevron = false) { store.splitLayerVoice(layer) }
            else Column(Modifier.semantics { liveRegion = LiveRegionMode.Polite }) {
                AmNavRow(CupertinoGlyph.Mic, stringResource(if (job.split) R.string.aclean_splitting else R.string.aclean_working, (job.progress * 100f).roundToInt()),
                    "$tag.cancel", value = stringResource(R.string.aclean_cancel), chevron = false) { store.cancelAudioClean() }
            }
        }
    }
}
