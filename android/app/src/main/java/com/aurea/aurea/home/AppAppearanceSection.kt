package com.aurea.aurea.home

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.aurea.aurea.R
import com.aurea.aurea.editor.AppAppearance
import com.aurea.aurea.editor.AppAppearanceState
import com.aurea.aurea.editor.AppBackdropRules
import com.aurea.aurea.editor.ImportedFace
import com.aurea.aurea.editor.UiFontChoice
import com.aurea.aurea.editor.UiFontKind
import com.aurea.aurea.editor.panels.AmCard
import com.aurea.aurea.editor.panels.AmChoiceRow
import com.aurea.aurea.editor.panels.AmNavRow
import com.aurea.aurea.editor.panels.AmParams
import com.aurea.aurea.editor.panels.AmToggleRow
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.PropertyRow
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.roundToInt

// =============================================================================
// 1.2.5: Personalizar o app › Fonte e fundo (par da `AppAppearanceSection` do
// AppCustomization.swift). No padrão de parâmetros do editor: cartões que
// recolhem, linha de escolha, régua para a opacidade e interruptores.
// =============================================================================

@Composable
internal fun AppAppearanceSection(store: EditorStore) {
    val context = LocalContext.current
    val look = AppAppearanceState.value
    val scope = rememberCoroutineScope()
    LaunchedEffect(Unit) { store.loadFonts() }
    // O seletor de fotos pausa o app: a gaveta dos Ajustes fica aberta para a resposta chegar
    // aqui (fechar no ON_PAUSE descartava esta tela e a imagem escolhida; ver HomeDrawerHold).
    androidx.compose.runtime.DisposableEffect(Unit) {
        HomeDrawerHold.count += 1
        onDispose { HomeDrawerHold.count -= 1 }
    }

    // As importadas por família, medidas fora da thread de UI (abrir cada fonte custa).
    val faces = store.fonts.filter { it.imported }.map { ImportedFace(it.family, it.weight, it.italic, it.path) }
    val families = remember(faces) { AppAppearance.importedFamilies(faces) }
    val measured by produceState<Pair<List<UiFontChoice>, Int>?>(null, families) {
        value = withContext(Dispatchers.IO) {
            val ok = families.filter { AppAppearanceState.choiceFits(context, it) }
            ok to (families.size - ok.size)
        }
    }
    val usable = measured?.first.orEmpty()
    val skipped = measured?.second ?: 0

    val defaultName = stringResource(R.string.look_font_default)
    val importedLabel = stringResource(R.string.look_font_imported)
    val choices = buildList {
        add(UiFontChoice() to defaultName)
        AppAppearance.BUNDLED.forEach { add(UiFontChoice(UiFontKind.Bundled, it.id) to it.name) }
        usable.forEach { add(it to importedLabel.format(it.id)) }
        // A escolhida continua na lista mesmo antes da medida das importadas terminar.
        if (none { it.first.same(look.font) }) add(look.font to importedLabel.format(look.font.id))
    }
    val selected = choices.indexOfFirst { it.first.same(look.font) }.coerceAtLeast(0)
    val rejected = stringResource(R.string.look_font_rejected)
    val resetDone = stringResource(R.string.cust_reset_done)
    val imageFailed = stringResource(R.string.look_bg_failed)
    var busy by remember { mutableStateOf(false) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) {
            busy = true
            scope.launch {
                if (!AppAppearanceState.setImage(context, uri)) store.showToast(imageFailed)
                busy = false
            }
        }
    }

    Column(Modifier.testTag("customize.look")) {
        GroupHeader(stringResource(R.string.look_group))
        AmParams {
            Column {
                AmCard(stringResource(R.string.look_font_title), tag = "customize.font") {
                    AmChoiceRow(stringResource(R.string.look_font), choices.map { it.second }, selected, "customize.font.pick") { i ->
                        val choice = choices.getOrNull(i)?.first ?: return@AmChoiceRow
                        if (!AppAppearanceState.setFont(context, choice)) store.showToast(rejected)
                    }
                    // A prévia na fonte da interface (que já é a escolhida).
                    Text(
                        stringResource(R.string.look_font_preview), maxLines = 1, overflow = TextOverflow.Ellipsis,
                        style = AureaType.of(17f, color = AureaColors.Text),
                        modifier = Modifier.fillMaxWidth().padding(horizontal = 11.dp, vertical = 8.dp).testTag("customize.font.preview"),
                    )
                    FontNote(stringResource(R.string.look_font_note))
                    if (skipped > 0) FontNote(stringResource(R.string.look_font_skipped, skipped))
                    AmNavRow(CupertinoGlyph.ArrowCounterclockwise, stringResource(R.string.cust_reset_section), "customize.font.reset",
                        enabled = !look.font.isDefault, chevron = false) {
                        AppAppearanceState.resetFont(context)
                        store.showToast(resetDone)
                    }
                }
                AmCard(stringResource(R.string.look_bg_title), tag = "customize.backdrop") {
                    val b = look.backdrop
                    if (b.hasImage) {
                        val previewLabel = stringResource(R.string.look_bg_preview)
                        Box(
                            Modifier.fillMaxWidth().padding(horizontal = 11.dp, vertical = 6.dp).height(72.dp)
                                .clip(RoundedCornerShape(5.dp)).background(AureaColors.EditorCanvas)
                                .drawBehind { AppAppearanceState.draw(this, null) }
                                .semantics { contentDescription = previewLabel }
                                .testTag("customize.backdrop.preview"),
                        )
                    }
                    AmNavRow(
                        CupertinoGlyph.Photo,
                        stringResource(if (b.hasImage) R.string.shape3d_image_change else R.string.shape3d_image_pick),
                        "customize.backdrop.pick", enabled = !busy,
                    ) { picker.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }
                    if (b.hasImage) {
                        val label = stringResource(R.string.look_bg_opacity)
                        PropertyRow(
                            label = label,
                            value = b.opacity * 100f,
                            unitsPerDp = 0.4f,
                            min = AppBackdropRules.MIN_OPACITY * 100f,
                            max = AppBackdropRules.MAX_OPACITY * 100f,
                            format = { "${it.roundToInt()}%" },
                            selected = false,
                            onSelect = {},
                            onGestureStart = {},
                            onValue = { AppAppearanceState.previewOpacity(it / 100f) },
                            onGestureEnd = { AppAppearanceState.setBackdrop(context, AppAppearanceState.value.backdrop) },
                            onTapValue = {},
                            modifier = Modifier.testTag("customize.backdrop.opacity"),
                            snaps = floatArrayOf(AppBackdropRules.DEFAULT_OPACITY * 100f),
                        )
                        AmToggleRow(stringResource(R.string.look_bg_timeline), b.timeline, Modifier.testTag("customize.backdrop.timeline")) {
                            AppAppearanceState.setBackdrop(context, b.copy(timeline = it))
                        }
                        AmToggleRow(stringResource(R.string.look_bg_graph), b.graph, Modifier.testTag("customize.backdrop.graph")) {
                            AppAppearanceState.setBackdrop(context, b.copy(graph = it))
                        }
                        AmNavRow(CupertinoGlyph.Trash, stringResource(R.string.look_bg_remove), "customize.backdrop.clear", chevron = false, danger = true) {
                            AppAppearanceState.clearImage(context)
                        }
                    }
                    FontNote(stringResource(R.string.look_bg_note))
                }
            }
        }
    }
}

/** Texto solto do cartão (recuo da coluna do rótulo). */
@Composable
private fun FontNote(text: String) {
    Text(
        text, style = AureaType.of(12f, color = AureaColors.Muted, lineHeight = 1.4f),
        modifier = Modifier.fillMaxWidth().padding(horizontal = 11.dp, vertical = 6.dp),
    )
}
