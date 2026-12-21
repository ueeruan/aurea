package com.aurea.aurea.autoedit

import android.app.Application
import android.net.Uri
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.aurea.aurea.R
import com.aurea.aurea.editor.ShellMenuSheet
import com.aurea.aurea.editor.panels.AmCard
import com.aurea.aurea.editor.panels.AmParams
import com.aurea.aurea.editor.panels.AmToggleRow
import com.aurea.aurea.effects.HyperEffectGate
import com.aurea.aurea.effects.HyperLockBadge
import com.aurea.aurea.engine.AureaEngine
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.i18n.AppText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.LayerType
import com.aurea.aurea.ui.theme.tocavel
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject
import kotlin.math.roundToInt

// =============================================================================
// 20/12/2026 "Model Edit by Aurea" (aba Modelos da Home) e AureaEdita (botão do
// editor). As duas portas mandam o mesmo pedido ao motor, Engine::model_edit:
// rampa de velocidade na batida, zoom alternando, chicote com borrão e queda de
// exposição no corte, Motion Tile, cor que alterna, RGB no tempo e AureaEnchance
// opcional (pago: quem decide é a interface, pelo portão dos efeitos Hyper).
// A tela só escolhe as opções; as regras são do motor. Par do iOS: ModelEdit.swift.
// =============================================================================

/** O tipo do AureaEnchance (o mesmo portão do navegador de efeitos). */
private const val EnchanceKey = "aurea.hyper.enchance"

/** AureaEnchance liberado para esta conta? (assinatura do efeito ou AureaHyper). */
internal fun modelEditEnchanceLocked(): Boolean = HyperEffectGate.locked(effectTypeId(EnchanceKey))

class ModelEditState(
    private val app: Application,
    private val engine: AureaEngine,
    private val scope: CoroutineScope,
    private val store: EditorStore,
) {
    /** A folha do AureaEdita aberta no editor. */
    var open by mutableStateOf(false)
        private set
    var enchance by mutableStateOf(false)
    var motionTile by mutableStateOf(true)
    var rgbTime by mutableStateOf(true)
    var muteClips by mutableStateOf(false)
    var running by mutableStateOf(false)
        private set
    var error by mutableStateOf<String?>(null)
        private set

    /** Abre a folha: o som dos clipes já vem desligado quando há uma camada de áudio (a música). */
    fun openSheet() {
        if (running) return
        if (store.playing) store.pause()
        error = null
        muteClips = store.layers.any { it.kind == LayerType.Audio.kind }
        if (modelEditEnchanceLocked()) enchance = false
        open = true
    }

    fun close() {
        if (running) return   // o motor não para no meio: a folha espera o fim
        open = false
    }

    /** AureaEdita: os clipes como estão, os cortes puxados para a batida. */
    fun apply() {
        if (running) return
        val request = JSONObject()
            .put("arrange", false)
            .put("enchance", enchance && !modelEditEnchanceLocked())
            .put("motionTile", motionTile)
            .put("rgbTime", rgbTime)
            .put("muteClips", muteClips)
            .toString()
        running = true; error = null
        scope.launch {
            try {
                val result = parse(withContext(Dispatchers.Default) { engine.modelEdit(request) })
                if (result != null && result.optBoolean("ok")) {
                    open = false
                    store.refreshNow()
                    store.showToast(AppText.get(app, R.string.aureaedita_done, result.optInt("clips"), bpm(result)))
                } else {
                    error = failure(result)
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (failure: Exception) {
                error = AppText.get(app, R.string.modeledit_failed, failure.message.orEmpty())
            } finally {
                running = false
            }
        }
    }

    /**
     * "Model Edit by Aurea" da aba Modelos: o projeto novo (1080×1440, 30 qps) já está aberto;
     * entra a música (se houver), depois os clipes em sequência na ordem escolhida, e o motor
     * arruma tudo em voltas de 4 batidas. Roda no escopo do editor (a Home já saiu da tela).
     */
    fun runFromHome(clips: List<Uri>, music: Uri?) {
        if (running || clips.isEmpty()) return
        val generation = store.projectGeneration
        running = true
        scope.launch {
            try {
                if (music != null) {
                    store.importAudio(music)
                    awaitImports()
                }
                if (generation != store.projectGeneration) return@launch
                store.importMediaPicks(clips.map { EditorStore.OmegaMediaPick(it, video = true) }, placement = 1)
                awaitImports()
                if (generation != store.projectGeneration) return@launch
                val request = JSONObject()
                    .put("arrange", true)
                    .put("blocks", maxOf(4, clips.size))
                    .put("enchance", !modelEditEnchanceLocked())
                    .put("muteClips", music != null)
                    .toString()
                if (store.playing) store.pause()
                store.setWorkVeil(AppText.get(app, R.string.modeledit_building))
                val result = try {
                    parse(withContext(Dispatchers.Default) { engine.modelEdit(request) })
                } finally { store.setWorkVeil(null) }
                if (generation != store.projectGeneration) return@launch
                store.refreshNow()
                if (result != null && result.optBoolean("ok")) {
                    store.seek(0)
                    store.showToast(AppText.get(app, R.string.modeledit_done, result.optInt("clips"), bpm(result)))
                } else {
                    store.errorMessage = failure(result)
                }
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (failure: Exception) {
                store.errorMessage = AppText.get(app, R.string.modeledit_failed, failure.message.orEmpty())
            } finally {
                running = false
            }
        }
    }

    /** As importações do EditorStore rodam no escopo dele; espera todas terminarem. */
    private suspend fun awaitImports() {
        delay(30)
        while (store.importing) delay(60)
    }

    private fun parse(raw: String): JSONObject? = runCatching { JSONObject(raw) }.getOrNull()

    private fun bpm(result: JSONObject): Int = result.optDouble("bpm", 0.0).takeIf { !it.isNaN() }?.roundToInt() ?: 0

    /** O "message" do motor (já no texto da pessoa); sem ele, o código do erro. */
    private fun failure(result: JSONObject?): String {
        val detail = result?.optString("message").orEmpty().ifBlank { result?.optString("error").orEmpty() }
        return if (detail.isBlank()) AppText.get(app, R.string.modeledit_failed_generic)
        else AppText.get(app, R.string.modeledit_failed, detail)
    }
}

// -----------------------------------------------------------------------------
// A folha do AureaEdita (padrão de parâmetros do AM: cartão, linhas de interruptor)
// -----------------------------------------------------------------------------

@Composable
internal fun AureaEditaSheet(store: EditorStore) {
    val state = store.modelEdit
    val locked = modelEditEnchanceLocked()
    var paywall by remember { mutableStateOf(false) }
    val title = stringResource(R.string.aureaedita_title)
    ShellMenuSheet(onDismiss = { state.close() }, maxHeightFraction = 0.88f) {
        AmParams {
            Column(Modifier.fillMaxWidth().padding(horizontal = 12.dp).testTag("aureaEdita.sheet")) {
                Row(Modifier.fillMaxWidth().padding(start = 8.dp, end = 8.dp, top = 6.dp).semantics(mergeDescendants = true) { heading() },
                    verticalAlignment = Alignment.CenterVertically) {
                    CupertinoIcon(CupertinoGlyph.WandStars, 18.dp, AureaColors.Accent)
                    Spacer(Modifier.width(8.dp))
                    Text(title, style = AureaType.Base.merge(TextStyle(fontSize = 17.sp, fontWeight = FontWeight.W600, color = AureaColors.Text)))
                }
                Text(
                    stringResource(R.string.aureaedita_intro),
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp).testTag("aureaEdita.intro"),
                    style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.Muted)),
                )
                val enabled = !state.running
                AmCard(stringResource(R.string.aureaedita_options), tag = "aureaEdita.card") {
                    val count = store.markers.size
                    val info = if (count > 0) stringResource(R.string.aureaedita_beats, count) else stringResource(R.string.aureaedita_no_beats)
                    Row(Modifier.fillMaxWidth().heightIn(min = 40.dp).padding(start = 11.dp, end = 8.dp).testTag("aureaEdita.beats")
                        .semantics(mergeDescendants = true) { contentDescription = info },
                        verticalAlignment = Alignment.CenterVertically) {
                        CupertinoIcon(CupertinoGlyph.MusicNote, 14.dp, AureaColors.FxTipText)
                        Spacer(Modifier.width(8.dp))
                        Text(info, style = AureaType.Base.merge(TextStyle(fontSize = 12.sp, color = AureaColors.FxTipText)))
                    }
                    val enchanceLabel = stringResource(R.string.aureaedita_enchance)
                    if (locked) {
                        val lockedText = stringResource(R.string.aureaedita_locked)
                        Box(Modifier.fillMaxWidth()) {
                            AmToggleRow(enchanceLabel, on = false,
                                modifier = Modifier.testTag("aureaEdita.toggle.enchance").semantics { stateDescription = lockedText },
                                enabled = enabled) { paywall = true }
                            HyperLockBadge(Modifier.align(Alignment.CenterEnd).padding(end = 64.dp))
                        }
                    } else {
                        AmToggleRow(enchanceLabel, state.enchance, Modifier.testTag("aureaEdita.toggle.enchance"), enabled) { state.enchance = it }
                    }
                    AmToggleRow(stringResource(R.string.aureaedita_motion_tile), state.motionTile,
                        Modifier.testTag("aureaEdita.toggle.motionTile"), enabled) { state.motionTile = it }
                    AmToggleRow(stringResource(R.string.aureaedita_rgb_time), state.rgbTime,
                        Modifier.testTag("aureaEdita.toggle.rgbTime"), enabled) { state.rgbTime = it }
                    AmToggleRow(stringResource(R.string.aureaedita_mute), state.muteClips,
                        Modifier.testTag("aureaEdita.toggle.mute"), enabled) { state.muteClips = it }
                }
                Spacer(Modifier.height(8.dp))
                if (state.running) {
                    val label = stringResource(R.string.aureaedita_applying)
                    Column(Modifier.fillMaxWidth().padding(horizontal = 8.dp, vertical = 6.dp).testTag("aureaEdita.progress")
                        .semantics(mergeDescendants = true) { stateDescription = label; liveRegion = LiveRegionMode.Polite }) {
                        Text(label, style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Text)))
                        Spacer(Modifier.height(6.dp))
                        LinearProgressIndicator(modifier = Modifier.fillMaxWidth(), color = AureaColors.Accent)
                    }
                }
                state.error?.let {
                    Text(it, modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp).testTag("aureaEdita.error")
                        .semantics { liveRegion = LiveRegionMode.Polite },
                        style = AureaType.Base.merge(TextStyle(fontSize = 13.sp, color = AureaColors.Warning)))
                }
                Row(Modifier.fillMaxWidth().padding(horizontal = 4.dp, vertical = 8.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    SheetButton(R.string.autoedit_close, "aureaEdita.close", primary = false, enabled = enabled, Modifier.weight(1f)) { state.close() }
                    SheetButton(R.string.aureaedita_apply, "aureaEdita.apply", primary = true, enabled = enabled, Modifier.weight(1f)) { state.apply() }
                }
            }
        }
    }
    if (paywall) com.aurea.aurea.hyper.PaywallDialog(
        com.aurea.aurea.hyper.PaidItem.effect(effectTypeId(EnchanceKey)), stringResource(R.string.aureaedita_enchance),
    ) { paywall = false }
}

@Composable
private fun SheetButton(label: Int, tag: String, primary: Boolean, enabled: Boolean, modifier: Modifier, onClick: () -> Unit) {
    val text = stringResource(label)
    Box(
        modifier.height(46.dp).clip(RoundedCornerShape(12.dp))
            .background(if (!enabled) AureaColors.Chip.copy(alpha = 0.5f) else if (primary) AureaColors.Accent else AureaColors.Chip)
            .testTag(tag)
            .semantics { role = Role.Button; contentDescription = text }
            .tocavel(enabled = enabled, shrink = 1f, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(text, style = AureaType.Base.merge(TextStyle(fontSize = 15.sp, fontWeight = FontWeight.W600,
            color = if (primary && enabled) AureaColors.OnAccent else AureaColors.Text)))
    }
}
