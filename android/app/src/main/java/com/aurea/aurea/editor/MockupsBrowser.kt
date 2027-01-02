package com.aurea.aurea.editor

import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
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
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.MinTab
import com.aurea.aurea.ui.ds.MinTabs
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel
import java.text.Normalizer

// =============================================================================
// 01/2027 — "Modelos" no adicionar: busca, categorias e a grade. Tocar abre a
// prévia; Adicionar põe no cabeçote e a ficha abre em seguida. Par do iOS:
// MockupsView.swift.
// =============================================================================

private const val ALL = ""
private const val FAVORITES = "♥"

/** Sem acento e em minúsculas: "cronometro" acha "Cronômetro". */
internal fun mockupSearchKey(text: String): String =
    Normalizer.normalize(text, Normalizer.Form.NFD).replace(Regex("\\p{Mn}+"), "").lowercase()

/** Os modelos da [category] ("" = todos, ♥ = favoritos) que têm todas as palavras de [query]. */
internal fun mockupFilter(models: List<MockupModel>, category: String, query: String, favorites: Set<String>): List<MockupModel> {
    val words = mockupSearchKey(query).split(' ').filter { it.isNotBlank() }
    return models.filter { m ->
        (category == ALL || (category == FAVORITES && m.id in favorites) || m.category == category) &&
            words.isEmpty() || (words.isNotEmpty() && (category != FAVORITES || m.id in favorites) &&
            mockupSearchKey(m.name + " " + m.words).let { key -> words.all { it in key } })
    }
}

@Composable
internal fun MockupsBrowser(store: EditorStore, onAdded: () -> Unit, onDismiss: () -> Unit) {
    val state = store.mockups
    LaunchedEffect(Unit) { state.load() }
    var category by rememberSaveable { mutableStateOf(ALL) }
    var query by rememberSaveable { mutableStateOf("") }
    var open by rememberSaveable { mutableStateOf<String?>(null) }
    val grid = rememberLazyGridState()
    val shown = remember(state.models, category, query, state.favorites) { mockupFilter(state.models, category, query, state.favorites) }
    val model = state.models.firstOrNull { it.id == open }
    Dialog(onDismissRequest = { if (open != null) open = null else onDismiss() }, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Column(Modifier.fillMaxSize().background(AureaColors.AddPanel).statusBarsPadding().navigationBarsPadding().testTag("mockups.browser")) {
            if (model != null) {
                BackHandler { open = null }
                val loved = model.id in state.favorites
                BrowserTopBar(model.name, CupertinoGlyph.ChevronLeft, stringResource(R.string.shape3d_back), "mockups.back", { open = null }) {
                    FavoriteButton(loved) { state.toggleFavorite(model.id) }
                }
                MockupDetail(store, model) { onAdded(); onDismiss() }
            } else {
                BrowserTopBar(stringResource(R.string.mock_title), CupertinoGlyph.Xmark, stringResource(R.string.editor_fechar), "mockups.close", onDismiss)
                SearchLine(query) { query = it; if (it.isNotBlank()) category = if (category == FAVORITES) FAVORITES else ALL }
                val tabs = listOf(MinTab(ALL, stringResource(R.string.mock_all), "mockups.cat.all")) +
                    (if (state.favorites.isEmpty() && category != FAVORITES) emptyList() else listOf(MinTab(FAVORITES, stringResource(R.string.mock_favorites), "mockups.cat.favorites"))) +
                    state.categories.map { MinTab(it.id, it.name, "mockups.cat.${it.id}") }
                MinTabs(tabs, category, { category = it; query = "" }, edge = 6.dp)
                LaunchedEffect(category) { grid.scrollToItem(0) }
                LazyVerticalGrid(
                    columns = GridCells.Adaptive(106.dp), state = grid,
                    modifier = Modifier.fillMaxWidth().weight(1f).testTag("mockups.grid"),
                    contentPadding = PaddingValues(start = 12.dp, end = 12.dp, top = 6.dp, bottom = 20.dp),
                    horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    items(shown, key = { it.id }) { m -> MockupCard(m, m.id in state.favorites, moving = !grid.isScrollInProgress) { open = m.id } }
                    if (shown.isEmpty()) item(span = { GridItemSpan(maxLineSpan) }) {
                        Text(stringResource(if (category == FAVORITES && query.isBlank()) R.string.mock_no_favorites else R.string.mock_empty), textAlign = TextAlign.Center,
                            modifier = Modifier.fillMaxWidth().padding(top = 48.dp, start = 24.dp, end = 24.dp), style = AureaType.of(14f, color = AureaColors.Muted))
                    }
                }
            }
        }
    }
}

@Composable
private fun FavoriteButton(on: Boolean, onClick: () -> Unit) {
    val label = stringResource(if (on) R.string.mock_unfavorite else R.string.mock_favorite)
    Box(Modifier.size(44.dp).testTag("mockups.favorite").semantics { contentDescription = label; selected = on }.tocavel(haptic = true, onClick = onClick), contentAlignment = Alignment.Center) {
        CupertinoIcon(if (on) CupertinoGlyph.HeartFill else CupertinoGlyph.Heart, 20.dp, if (on) AureaColors.Accent else AureaColors.Text)
    }
}

@Composable
private fun SearchLine(query: String, onChange: (String) -> Unit) {
    val hint = stringResource(R.string.mock_search)
    val focus = LocalFocusManager.current
    Row(
        Modifier.fillMaxWidth().padding(start = 12.dp, end = 12.dp, top = 8.dp).heightIn(min = 44.dp).clip(RoundedCornerShape(12.dp))
            .background(AureaColors.AddPanelDeep).padding(start = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(CupertinoGlyph.Search, 17.dp, AureaColors.Muted)
        Spacer(Modifier.width(9.dp))
        Box(Modifier.weight(1f)) {
            BasicTextField(query, onValueChange = onChange, singleLine = true, cursorBrush = SolidColor(AureaColors.Accent),
                textStyle = AureaType.of(15f, color = AureaColors.Text), keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = { focus.clearFocus() }),
                modifier = Modifier.fillMaxWidth().testTag("mockups.search").semantics { contentDescription = hint })
            if (query.isEmpty()) Text(hint, Modifier.clearAndSetSemantics { }, style = AureaType.of(15f, color = AureaColors.Muted))
        }
        if (query.isNotEmpty()) {
            val clear = stringResource(R.string.mock_clear)
            Box(Modifier.size(44.dp).semantics { contentDescription = clear }.tocavel { onChange("") }, contentAlignment = Alignment.Center) {
                CupertinoIcon(CupertinoGlyph.Xmark, 14.dp, AureaColors.Muted)
            }
        }
    }
}

@Composable
private fun MockupCard(model: MockupModel, loved: Boolean, moving: Boolean, onClick: () -> Unit) {
    Column(Modifier.testTag("mockups.item.${model.id}").semantics(mergeDescendants = true) { role = Role.Button }.tocavel(shrink = 0.97f, onClick = onClick)) {
        Box(Modifier.fillMaxWidth().aspectRatio(MOCKUP_FRAME_W / MOCKUP_FRAME_H.toFloat()).clip(RoundedCornerShape(12.dp)).background(AureaColors.AddPanelDeep)) {
            MockupPreview(model.id, playing = moving, full = false, Modifier.fillMaxSize())
            if (loved) CupertinoIcon(CupertinoGlyph.HeartFill, 13.dp, AureaColors.Accent, Modifier.align(Alignment.TopEnd).padding(7.dp))
        }
        Text(model.name, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 5.dp, start = 2.dp, end = 2.dp), style = AureaType.of(12f, FontWeight.W500, color = AureaColors.Text))
    }
}

/** A prévia grande, a música (só nos modelos que tocam) e Adicionar. */
@Composable
private fun MockupDetail(store: EditorStore, model: MockupModel, onAdded: () -> Unit) {
    val state = store.mockups
    val sounds = remember(model.id, store.layers) { if (model.music) state.sounds() else emptyList() }
    var sound by remember(model.id) { mutableStateOf(sounds.firstOrNull()?.layer ?: 0L) }
    val picker = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) {
            // A música entra no projeto junto com o modelo: um desfazer tira os dois.
            val mark = state.begin()?.optLong("mark", -1L) ?: -1L
            store.importForMockup(uri, sound = true) { if (state.add(model, it, mark)) onAdded() }
        }
    }
    Column(Modifier.fillMaxSize().testTag("mockups.detail"), horizontalAlignment = Alignment.CenterHorizontally) {
        Column(Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
            Spacer(Modifier.height(14.dp))
            MockupPreview(model.id, playing = true, full = true,
                Modifier.widthIn(max = 300.dp).fillMaxWidth().aspectRatio(MOCKUP_FRAME_W / MOCKUP_FRAME_H.toFloat()).clip(RoundedCornerShape(18.dp)))
            if (model.music) {
                Text(stringResource(R.string.mock_which_music), modifier = Modifier.fillMaxWidth().padding(top = 18.dp, bottom = 2.dp).semantics { heading() },
                    style = AureaType.of(13f, FontWeight.W600, color = AureaColors.Muted))
                sounds.forEach { s -> PickLine(s.name, s.layer == sound, "mockups.sound.${s.layer}") { sound = if (sound == s.layer) 0L else s.layer } }
                PickLine(stringResource(R.string.mock_import_music), false, "mockups.sound.import", plus = true) { picker.launch(arrayOf("audio/*", "video/*")) }
            }
        }
        Box(
            Modifier.padding(horizontal = 20.dp, vertical = 12.dp).fillMaxWidth().heightIn(min = 50.dp).clip(RoundedCornerShape(14.dp)).background(AureaColors.Accent)
                .testTag("mockups.add").tocavel(haptic = true) { if (state.add(model, sound)) onAdded() },
            contentAlignment = Alignment.Center,
        ) { Text(stringResource(R.string.mock_add), style = AureaType.of(16f, FontWeight.W600, color = AureaColors.OnAccent)) }
    }
}

@Composable
private fun PickLine(text: String, on: Boolean, tag: String, plus: Boolean = false, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = 46.dp).testTag(tag).semantics(mergeDescendants = true) { selected = on; role = if (plus) Role.Button else Role.RadioButton }
            .tocavel(shrink = 1f, role = null, onClick = onClick),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(if (plus) CupertinoGlyph.Plus else CupertinoGlyph.MusicNote, 17.dp, if (on || plus) AureaColors.Accent else AureaColors.Muted)
        Text(text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f).padding(horizontal = 12.dp), style = AureaType.of(15f, color = AureaColors.Text))
        if (on) CupertinoIcon(CupertinoGlyph.CheckmarkAlt, 16.dp, AureaColors.Accent)
    }
}
