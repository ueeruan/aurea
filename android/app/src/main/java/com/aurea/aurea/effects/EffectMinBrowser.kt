package com.aurea.aurea.effects

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.itemsIndexed
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.disabled
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.DialogWindowProvider
import com.aurea.aurea.R
import com.aurea.aurea.engine.EffectCatalogEntry
import com.aurea.aurea.state.EditorStore
import com.aurea.aurea.ui.ds.MinDot
import com.aurea.aurea.ui.ds.MinTab
import com.aurea.aurea.ui.ds.MinTabs
import com.aurea.aurea.ui.ds.minText
import com.aurea.aurea.ui.theme.AureaColors
import com.aurea.aurea.ui.theme.AureaSkin
import com.aurea.aurea.ui.theme.AureaType
import com.aurea.aurea.ui.theme.CupertinoGlyph
import com.aurea.aurea.ui.theme.CupertinoIcon
import com.aurea.aurea.ui.theme.tocavel

// =============================================================================
// ADICIONAR EFEITO SEM CAIXAS (31/12/2026): meia tela, com a prévia à vista. Tocar num
// efeito EXPERIMENTA na camada; "Usar" confirma, "Cancelar" tira. Trocar de efeito
// desfaz o anterior: fica sempre um único passo de desfazer. Par do iOS: EffectMinBrowser.swift.
// =============================================================================

/** O efeito em experiência. Só desfaz o próprio passo: se algo mudou depois, ele fica. */
@Stable
internal class EffectTrial(private val store: EditorStore) {
    var ref by mutableStateOf<EffectRef?>(null)
        private set
    private var depth = -1
    private var added = emptySet<Int>()

    fun revert() {
        if (ref == null) return
        ref = null
        if (added.isEmpty() || store.effects.none { it.effectId in added }) return
        if (store.undoSteps() == depth) store.undo()
        else added.forEach { id -> if (store.effects.any { it.effectId == id }) store.removeEffectWithUndo(id) }
        added = emptySet()
    }

    fun start(entry: EffectCatalogEntry, preset: Int) {
        revert()
        val before = store.effects.mapTo(HashSet()) { it.effectId }
        if (preset < 0) store.addEffect(entry.typeId) else store.addEffectWithPreset(entry.typeId, preset)
        added = store.effects.map { it.effectId }.filterTo(HashSet()) { it !in before }
        depth = store.undoSteps()
        ref = if (added.isEmpty()) null else EffectRef(entry.typeId, preset)
    }

    /** Confirmado: o passo fica como está. */
    fun keep() { ref = null; added = emptySet() }
}

/** O que só faz sentido confirmado (IA ou retiming demorados): aplica direto, como antes. */
internal fun effectTriesOut(typeId: Int): Boolean =
    effectToolOf(typeId) == null && typeId != com.aurea.aurea.editor.panels.effectTypeId("aurea.key.rotobrush")

private const val TAB_FOR_YOU = "foryou"
private const val TAB_FAVORITES = "favorites"
private const val TAB_RECENTS = "recents"
private const val TAB_NEW = "new"
internal const val TAB_PLUGINS = "plugins"

@Composable
internal fun MinEffectBrowser(
    store: EditorStore,
    trial: EffectTrial,
    entries: List<EffectCatalogEntry>,
    recommended: List<EffectCatalogEntry>,
    recents: List<EffectCatalogEntry>,
    favorites: List<EffectCatalogEntry>,
    groups: List<Pair<EffectGroup, List<EffectCatalogEntry>>>,
    custom: List<CustomEffectCategory>,
    chips: List<String>,
    onChips: (List<String>) -> Unit,
    startOnPlugins: Boolean,
    selectTab: String?,
    onTabTaken: () -> Unit,
    scope: (@Composable () -> Unit)?,
    onTry: (EffectCatalogEntry) -> Unit,
    onDetail: (List<EffectCatalogEntry>, Int) -> Unit,
    onFavorite: (EffectRef) -> Unit,
    isFavorite: (EffectRef) -> Boolean,
    onNewCategory: () -> Unit,
    customPage: @Composable (CustomEffectCategory) -> Unit,
    onUse: () -> Unit,
    onCancel: () -> Unit,
) {
    val window = (LocalView.current.parent as? DialogWindowProvider)?.window
    SideEffect { window?.setDimAmount(0f) }
    val config = LocalConfiguration.current
    val side = config.screenWidthDp > config.screenHeightDp && config.screenWidthDp >= 560
    var tall by remember { mutableStateOf(false) }
    var tab by remember { mutableStateOf(if (startOnPlugins) TAB_PLUGINS else TAB_FOR_YOU) }
    LaunchedEffect(selectTab) { if (selectTab != null) { tab = selectTab; onTabTaken() } }
    var query by remember { mutableStateOf("") }
    val searching = query.isNotBlank() || chips.isNotEmpty()
    val keyboard = LocalSoftwareKeyboardController.current
    val focus = LocalFocusManager.current
    val cancel by rememberUpdatedState(onCancel)
    val hasTrial by rememberUpdatedState(trial.ref != null)
    BackHandler(enabled = searching) { query = ""; onChips(emptyList()); focus.clearFocus() }

    Box(
        Modifier.fillMaxSize().pointerInput(Unit) { detectTapGestures { if (!hasTrial) cancel() } }.imePadding(),
        contentAlignment = if (side) Alignment.CenterEnd else Alignment.BottomCenter,
    ) {
        Column(
            (if (side) Modifier.width(400.dp).fillMaxHeight().padding(8.dp) else Modifier.widthIn(max = 620.dp).fillMaxWidth().fillMaxHeight(if (tall || searching) 0.9f else 0.54f))
                .clip(if (side) RoundedCornerShape(26.dp) else RoundedCornerShape(topStart = 26.dp, topEnd = 26.dp))
                .background(AureaSkin.panel).pointerInput(Unit) { detectTapGestures { } }
                .navigationBarsPadding().testTag("effects.home"),
        ) {
            if (!side) Box(
                Modifier.fillMaxWidth().height(20.dp).pointerInput(Unit) {
                    var moved = 0f
                    detectVerticalDragGestures(onDragStart = { moved = 0f }, onDragEnd = {
                        if (moved < -24.dp.toPx()) tall = true
                        else if (moved > 24.dp.toPx()) { if (tall) tall = false else if (!hasTrial) cancel() }
                    }) { _, dy -> moved += dy }
                },
                contentAlignment = Alignment.Center,
            ) { Box(Modifier.size(34.dp, 3.5.dp).background(AureaColors.Muted.copy(alpha = 0.45f), RoundedCornerShape(2.dp))) }
            SearchLine(query, { query = it }, chips, onChips, { keyboard?.hide(); focus.clearFocus() }) {
                if (searching) { query = ""; onChips(emptyList()); keyboard?.hide(); focus.clearFocus() } else onCancel()
            }
            if (searching) {
                SearchHits(store, trial, entries, query, chips, onChips, { keyboard?.hide(); onTry(it) }, onDetail, Modifier.weight(1f))
            } else {
                val tabs = buildList {
                    add(MinTab(TAB_FOR_YOU, stringResource(R.string.social_all), "effects.category.foryou"))
                    if (favorites.isNotEmpty()) add(MinTab(TAB_FAVORITES, stringResource(R.string.amin_favorites), "effects.category.favorites"))
                    if (recents.isNotEmpty()) add(MinTab(TAB_RECENTS, stringResource(R.string.amin_recents), "effects.category.recents"))
                    custom.forEach { add(MinTab(it.id, it.name, "effects.category.${it.id}")) }
                    groups.forEach { (g, list) -> if (g != EffectGroup.Plugins && list.isNotEmpty()) add(MinTab(g.id, stringResource(effectGroupLabelRes(g)), "effects.category.${g.id}")) }
                    add(MinTab(TAB_PLUGINS, stringResource(R.string.fxui_group_plugins), "effects.plugins"))
                    add(MinTab(TAB_NEW, "+ " + stringResource(R.string.amin_new_category), "effects.category.new"))
                }
                val now = if (tabs.any { it.id == tab }) tab else TAB_FOR_YOU
                MinTabs(tabs, now, { if (it == TAB_NEW) onNewCategory() else tab = it })
                scope?.invoke()
                val own = custom.firstOrNull { it.id == now }
                Box(Modifier.fillMaxWidth().weight(1f)) {
                    key(now) {
                        when {
                            own != null -> customPage(own)
                            now == TAB_PLUGINS -> {
                                val installed = groups.firstOrNull { it.first == EffectGroup.Plugins }?.second.orEmpty()
                                var manage by remember { mutableStateOf(startOnPlugins || installed.isEmpty()) }
                                if (manage) PluginManagerPane(store, Modifier.fillMaxSize())
                                else EffectGrid(store, trial, installed, onTry, onDetail, Modifier.fillMaxSize()) {
                                    Text(stringResource(R.string.amin_manage_plugins), style = minText(true, 13f).copy(color = AureaSkin.brand),
                                        modifier = Modifier.testTag("effects.plugins.manage").tocavel(shrink = 0.98f) { manage = true }.padding(vertical = 12.dp))
                                }
                            }
                            else -> EffectGrid(
                                store, trial,
                                when (now) {
                                    TAB_FOR_YOU -> recommended
                                    TAB_FAVORITES -> favorites
                                    TAB_RECENTS -> recents
                                    else -> groups.firstOrNull { it.first.id == now }?.second.orEmpty()
                                },
                                onTry, onDetail, Modifier.fillMaxSize(),
                            )
                        }
                    }
                }
            }
            TrialBar(trial.ref, isFavorite, onFavorite, onInfo = {
                val type = trial.ref?.typeId
                entries.firstOrNull { it.typeId == type }?.let { onDetail(listOf(it), 0) }
            }, onCancel, onUse)
        }
    }
}

@Composable
private fun SearchLine(query: String, onQuery: (String) -> Unit, chips: List<String>, onChips: (List<String>) -> Unit, onDone: () -> Unit, onClose: () -> Unit) {
    val close = stringResource(R.string.common_close)
    val hint = stringResource(R.string.amin_search_effect)
    var focused by remember { mutableStateOf(false) }
    Row(Modifier.fillMaxWidth().height(46.dp).padding(start = 20.dp, end = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        CupertinoIcon(CupertinoGlyph.Search, 17.dp, AureaColors.Muted)
        Spacer(Modifier.width(10.dp))
        if (chips.isNotEmpty()) Row(Modifier.widthIn(max = 170.dp).horizontalScroll(rememberScrollState())) {
            chips.forEach { tag ->
                val label = effectTagLabelRes(tag)?.let { stringResource(it) } ?: tag
                Text("$label  ×", maxLines = 1, style = minText(true, 13.5f).copy(color = AureaSkin.brand),
                    modifier = Modifier.testTag("effects.search.chip.$tag").tocavel(shrink = 0.96f) { onChips(chips - tag) }.padding(end = 10.dp, top = 12.dp, bottom = 12.dp))
            }
        }
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterStart) {
            if (query.isEmpty() && chips.isEmpty()) Text(hint, maxLines = 1, style = minText(false, 14.5f))
            BasicTextField(
                query, onQuery, singleLine = true, textStyle = AureaType.of(14.5f, color = AureaColors.Text), cursorBrush = SolidColor(AureaSkin.brand),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search), keyboardActions = KeyboardActions(onSearch = { onDone() }),
                modifier = Modifier.fillMaxWidth().padding(vertical = 12.dp).onFocusChanged { focused = it.isFocused }.testTag("effects.search.field").semantics { contentDescription = hint },
            )
        }
        Box(Modifier.size(44.dp).testTag("effects.close").semantics { contentDescription = close }.tocavel(onClick = onClose), contentAlignment = Alignment.Center) {
            CupertinoIcon(CupertinoGlyph.Xmark, 16.dp, AureaColors.Text)
        }
    }
}

@Composable
private fun SearchHits(
    store: EditorStore, trial: EffectTrial, entries: List<EffectCatalogEntry>, query: String, chips: List<String>,
    onChips: (List<String>) -> Unit, onTry: (EffectCatalogEntry) -> Unit, onDetail: (List<EffectCatalogEntry>, Int) -> Unit, modifier: Modifier,
) {
    val index = rememberEffectSearchIndex(entries)
    val labels = LinkedHashMap<String, String>().apply { EffectTagIds.forEach { t -> effectTagLabelRes(t)?.let { put(t, stringResource(it)) } } }
    val locale = LocalConfiguration.current.locales[0]
    val hits = remember(entries, index, query, chips, locale) {
        val base = effectsWithTags(entries, chips) { index.tags[it.typeId].orEmpty() }
        if (query.isNotBlank()) searchEffects(base, index.docs, query, index.fields) else sortedByName(base, locale) { index.names[it.typeId] ?: it.name }
    }
    val tags = remember(query, chips, labels) { matchingTags(labels, query, chips).distinct() }
    Column(modifier.fillMaxWidth()) {
        if (tags.isNotEmpty()) MinTabs(tags.map { MinTab(it, "#" + (labels[it] ?: it), "effects.search.tag.$it") }, null, { onChips(chips + it) }, size = 13f)
        EffectGrid(store, trial, hits, onTry, onDetail, Modifier.fillMaxWidth().weight(1f), empty = R.string.effect_empty_search)
    }
}

@Composable
private fun EffectGrid(
    store: EditorStore, trial: EffectTrial, entries: List<EffectCatalogEntry>, onTry: (EffectCatalogEntry) -> Unit,
    onDetail: (List<EffectCatalogEntry>, Int) -> Unit, modifier: Modifier, empty: Int = R.string.effect_empty_category, header: (@Composable () -> Unit)? = null,
) {
    val state = rememberLazyGridState()
    val list = remember(entries) { entries.distinctBy { it.typeId } }
    val scope = LocalNullEffectScope.current
    CompositionLocalProvider(LocalFxThumbnailWork provides !state.isScrollInProgress) {
        LazyVerticalGrid(
            GridCells.Adaptive(100.dp), modifier.testTag("effects.grid"), state = state,
            contentPadding = PaddingValues(start = 20.dp, end = 20.dp, top = 4.dp, bottom = 10.dp),
            horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            if (header != null) item(key = "header", span = { GridItemSpan(maxLineSpan) }) { header() }
            if (list.isEmpty()) item(key = "empty", span = { GridItemSpan(maxLineSpan) }) {
                Text(stringResource(empty), textAlign = TextAlign.Center, style = minText(false, 13.5f), modifier = Modifier.padding(vertical = 28.dp))
            }
            itemsIndexed(list, key = { _, e -> e.typeId }) { i, e ->
                EffectCell(store, e, on = trial.ref?.typeId == e.typeId, enabled = scope == null || e.typeId in scope, onDetail = { onDetail(list, i) }) { onTry(e) }
            }
        }
    }
}

@Composable
private fun EffectCell(store: EditorStore, entry: EffectCatalogEntry, on: Boolean, enabled: Boolean, onDetail: () -> Unit, onClick: () -> Unit) {
    val name = pickerEntryName(entry)
    val details = stringResource(R.string.amin_details)
    Column(
        Modifier.fillMaxWidth().testTag("effects.card.${effectCardId(entry.typeId)}").alpha(if (enabled) 1f else 0.35f)
            .semantics(mergeDescendants = true) {
                contentDescription = name; selected = on; role = Role.Button
                if (!enabled) disabled()
                customActions = listOf(CustomAccessibilityAction(details) { onDetail(); true })
            }
            .tocavel(shrink = 0.97f, role = null, onLongClick = onDetail) { if (enabled) onClick() },
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(Modifier.fillMaxWidth().aspectRatio(1.57f).clip(RoundedCornerShape(12.dp))) {
            EffectAfterPreview(entry, store.effectPreviews, store.effectPrefs.previewsEnabled)
            EffectBadge(entry, Modifier.align(Alignment.TopEnd).padding(4.dp))
        }
        Spacer(Modifier.height(5.dp))
        Text(name, maxLines = 1, overflow = TextOverflow.Ellipsis, style = minText(on, 12f))
        Spacer(Modifier.height(3.dp))
        MinDot(on)
    }
}

/** Cancelar · favorito e detalhes do efeito em experiência · Usar. */
@Composable
private fun TrialBar(ref: EffectRef?, isFavorite: (EffectRef) -> Boolean, onFavorite: (EffectRef) -> Unit, onInfo: () -> Unit, onCancel: () -> Unit, onUse: () -> Unit) {
    Row(Modifier.fillMaxWidth().height(58.dp).padding(horizontal = 20.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(R.string.common_cancel), maxLines = 1, style = minText(false, 14.5f),
            modifier = Modifier.testTag("effects.trial.cancel").tocavel(shrink = 0.96f, onClick = onCancel).padding(vertical = 13.dp))
        Spacer(Modifier.weight(1f))
        if (ref != null) {
            val fav = isFavorite(ref)
            BarIcon(if (fav) CupertinoGlyph.StarFill else CupertinoGlyph.Star, stringResource(if (fav) R.string.amin_unfavorite else R.string.amin_favorite), "effects.trial.favorite") { onFavorite(ref) }
            BarIcon(CupertinoGlyph.InfoCircle, stringResource(R.string.amin_details), "effects.trial.details", onInfo)
            Spacer(Modifier.width(8.dp))
        }
        Box(
            Modifier.height(40.dp).widthIn(min = 100.dp).alpha(if (ref != null) 1f else 0.35f).clip(RoundedCornerShape(20.dp)).background(AureaSkin.brand)
                .testTag("effects.trial.use").semantics { if (ref == null) disabled() }.tocavel(enabled = ref != null, onClick = onUse).padding(horizontal = 24.dp),
            contentAlignment = Alignment.Center,
        ) { Text(stringResource(R.string.amin_use), maxLines = 1, style = AureaType.of(14.5f, FontWeight.Bold, color = AureaColors.OnAction)) }
    }
}

@Composable
private fun BarIcon(glyph: Char, label: String, tag: String, onClick: () -> Unit) {
    Box(Modifier.size(44.dp).testTag(tag).semantics { contentDescription = label }.tocavel(onClick = onClick), contentAlignment = Alignment.Center) {
        CupertinoIcon(glyph, 20.dp, AureaColors.Text)
    }
}
